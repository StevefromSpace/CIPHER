#include "cipher/model_tool_loop.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <set>
#include <sstream>
#include <utility>

namespace cipher {

namespace {

constexpr int kNoProgressResults = 3;
constexpr char kToolRequestMarker[] = "TOOL_CALL:";
constexpr char kToolRequestPrefix[] = "TOOL_CALL: ";

std::string trim(const std::string& text) {
    const std::size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    const std::size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

constexpr char kMalformedObservation[] =
    "Observation: your last reply was not one valid tool request, so nothing was run. "
    "Reply with exactly one line, TOOL_CALL: <tool id> <argument>, or answer in plain text.";

enum class ArgumentMode { None, Required, Optional };

// Only these tools take a model-supplied argument; every other offered tool must be requested bare.
ArgumentMode argument_mode(const std::string& tool_id) {
    if (tool_id == "filesystem.read" || tool_id == "memory.search") return ArgumentMode::Required;
    if (tool_id == "filesystem.list") return ArgumentMode::Optional;
    return ArgumentMode::None;
}

bool argument_fits(const std::string& tool_id, const std::string& argument) {
    const ArgumentMode mode = argument_mode(tool_id);
    if (mode == ArgumentMode::None) return argument.empty();
    if (mode == ArgumentMode::Required) return !argument.empty();
    return true;
}

// Every model answer is the model's, not verified by CIPHER; the trace says which tools actually ran.
std::string with_trace(const std::string& answer, const std::vector<std::string>& ran) {
    if (ran.empty()) return answer + "\n\n[CIPHER ran no tools; the answer above is the model's, not verified by CIPHER.]";
    std::string trace = "\n\n[CIPHER ran:";
    for (const std::string& call : ran) trace += " " + call + ";";
    return answer + trace + " the answer above is the model's, not verified by CIPHER.]";
}

std::string join_calls(const std::vector<std::string>& ran) {
    std::string calls;
    for (const std::string& call : ran) calls += (calls.empty() ? "" : "; ") + call;
    return calls;
}

// Hitting the round cap after tools ran must not claim that nothing ran.
std::string round_limit_answer(const std::vector<std::string>& ran) {
    if (ran.empty()) return "Tool call limit reached. Nothing was run.";
    return "Tool call limit reached. Nothing more was run. Calls that ran: " + join_calls(ran) + ".";
}

// "Nothing was run." is true only when no call ran earlier in this turn.
std::string stop_with_ran(const std::string& reason, const std::vector<std::string>& ran) {
    if (ran.empty()) return reason + " Nothing was run.";
    return reason + " Calls that ran earlier in this turn: " + join_calls(ran) + ".";
}

bool has_control_char(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

// Fail-closed folding for the verification gate: ASCII letters fold by case; every non-ASCII byte becomes one
// placeholder, so a name that differs only by non-ASCII case (for example UTF-8 U+00C9 vs U+00E9) still
// matches and demands a read. It over-gates other same-shape names, never under-gates.
// shortcut: a case pair whose UTF-8 lengths differ (for example U+00DF vs U+1E9E) is not matched.
std::string lowered(const std::string& text) {
    std::string result = text;
    for (char& c : result) {
        const unsigned char u = static_cast<unsigned char>(c);
        c = u >= 0x80 ? '' : static_cast<char>(std::tolower(u));
    }
    return result;
}

// Adds the paths of the files in a filesystem.list result, relative to the listed folder. Folder names end with '/'.
// A capped listing ("... N more not shown") hides names, so the folder is remembered as truncated.
void add_listed_files(std::string folder, const std::string& listing, std::vector<std::string>& paths,
                      std::vector<std::string>& truncated_folders) {
    while (!folder.empty() && folder.back() == '/') folder.pop_back();
    if (folder == ".") folder.clear();
    if (listing.find("\n... ") != std::string::npos || listing.rfind("... ", 0) == 0) truncated_folders.push_back(folder);
    std::size_t start = 0;
    while (start < listing.size()) {
        std::size_t end = listing.find('\n', start);
        if (end == std::string::npos) end = listing.size();
        const std::string name = listing.substr(start, end - start);
        if (!name.empty() && name.back() != '/' && name.front() != '(' && name.rfind("...", 0) != 0) {
            paths.push_back(folder.empty() ? name : folder + "/" + name);
        }
        start = end + 1;
    }
}

// Case-insensitive, and the name must sit at letter/digit boundaries, so "status.txt" does not match "status.txt2".
bool mentions_word(const std::string& text, const std::string& name) {
    const std::string haystack = lowered(text);
    const std::string needle = lowered(name);
    const auto is_word_char = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; };
    for (std::size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) {
        const bool starts_word = at == 0 || !is_word_char(haystack[at - 1]);
        const std::size_t after = at + needle.size();
        const bool ends_word = after >= haystack.size() || !is_word_char(haystack[after]);
        if (starts_word && ends_word) return true;
    }
    return false;
}

// Verification: a file the question names and the listing showed must be read at that exact path before the model may answer.
std::string first_unread_named_file(const std::string& question, const std::vector<std::string>& listed_paths,
                                    const std::set<std::string>& read_paths) {
    for (const std::string& path : listed_paths) {
        const std::size_t slash = path.rfind('/');
        const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
        if (read_paths.count(path) == 0 && mentions_word(question, name)) return path;
    }
    return "";
}

// Fail-closed for a truncated listing: any question word shaped like a file name ("name.ext") that was not read at a
// path inside such a folder counts as named-but-unlisted and must be read first.
// shortcut: names without a dot are not caught; upgrade with paging in filesystem.list.
std::string first_unread_name_in_truncated_folder(const std::string& question, const std::vector<std::string>& folders,
                                                  const std::set<std::string>& read_paths) {
    if (folders.empty()) return "";
    std::istringstream words(question);
    std::string word;
    while (words >> word) {
        while (!word.empty() && std::ispunct(static_cast<unsigned char>(word.back())) && word.back() != '/') word.pop_back();
        const std::size_t dot = word.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= word.size()) continue;
        for (const std::string& folder : folders) {
            const std::string path = folder.empty() ? word : folder + "/" + word;
            if (read_paths.count(path) == 0) return path;
        }
    }
    return "";
}

// The trimmed reply must be one line: "TOOL_CALL: <id>" or "TOOL_CALL: <id> <argument>". The argument is
// everything after the first space and stays untrusted text; the tool's own validation judges it.
bool parse_tool_request(const std::string& trimmed, std::string& tool_id, std::string& argument) {
    const std::string prefix = kToolRequestPrefix;
    if (trimmed.rfind(prefix, 0) != 0) return false;
    const std::string rest = trimmed.substr(prefix.size());
    if (has_control_char(rest)) return false;
    const std::size_t space = rest.find(' ');
    tool_id = rest.substr(0, space);
    argument = space == std::string::npos ? "" : trim(rest.substr(space + 1));
    return !tool_id.empty() && argument.size() <= ModelToolLoop::kMaxArgumentBytes;
}

} // namespace

std::vector<std::string> model_offered_tool_ids() {
    return {"time.now", "system.info", "filesystem.read", "filesystem.list", "memory.search"};
}

ModelToolLoop::ModelToolLoop(IAssistantBackend& backend,
                             ToolRegistry& registry,
                             ModelToolConfirmation confirm,
                             double timeout_seconds,
                             const std::vector<std::string>& offered_tool_ids)
    : backend_(backend),
      registry_(registry),
      confirm_(std::move(confirm)),
      timeout_seconds_(timeout_seconds) {
    for (const std::string& id : offered_tool_ids) {
        if (registry_.find(id) != nullptr) offered_.push_back(id);
    }
}

std::string ModelToolLoop::build_prompt(const std::string& question, const std::vector<std::string>& results) const {
    // The question leads: a small local model skips the tool protocol when the tool list comes first.
    std::string prompt = "Question: " + question + "\n\n"
        "You may request one tool by replying with exactly one line: TOOL_CALL: <tool id>\n"
        "A tool that takes an argument is requested as: TOOL_CALL: <tool id> <argument>\n";
    // Only offered tool names may appear in the prompt, so the example depends on the offered list.
    if (std::find(offered_.begin(), offered_.end(), "filesystem.read") != offered_.end()) {
        prompt += "Example for a file: TOOL_CALL: filesystem.read todo.txt\n";
    }
    prompt += "You may use several tools one after another, one per reply.\n"
        "Available tools:\n";
    for (const std::string& id : offered_) {
        prompt += "- " + id + ": " + registry_.find(id)->description + "\n";
    }
    prompt += "You cannot see files or notes yourself; request a tool to get them.\n"
        "If no tool is needed, answer the question directly.\n";
    for (const std::string& result : results) {
        prompt += "\n" + result + "\n";
    }
    if (!results.empty()) {
        prompt += "\nIf the tool results answer the question, reply in plain text with no TOOL_CALL line.\n";
    }
    return prompt;
}

std::string ModelToolLoop::run(const std::string& question) {
    // Fail closed: tool output is only ever sent over a verified local route.
    if (backend_.capabilities().processing_route != ProcessingRoute::VerifiedLocal) {
        return "ask stopped: the backend is not a verified local route. Nothing was run.";
    }

    std::vector<std::string> results;
    std::set<std::string> seen_calls;
    std::vector<std::string> ran;
    std::vector<std::string> listed_files;
    std::vector<std::string> truncated_folders;
    std::set<std::string> read_files;
    std::vector<std::string> requested;  // every well-formed request in order, repeats included
    std::string last_output;
    int same_output_streak = 0;
    int failures = 0;
    int unverified_answers = 0;
    for (int round = 1; round <= kMaxModelRounds; ++round) {
        AssistantRequest request;
        request.prompt = build_prompt(question, results);
        request.local_only = true;
        request.request_tools = false;
        request.timeout_seconds = timeout_seconds_;

        const AssistantResponse response = AssistantManager::submit(&backend_, request);
        if (!response.is_ok()) {
            return "ask failed (" + to_string(response.status) + "): " + response.error.value_or("no details");
        }

        const std::string reply = trim(response.text);
        if (reply.find(kToolRequestMarker) == std::string::npos) {
            std::string unread = first_unread_named_file(question, listed_files, read_files);
            if (unread.empty()) unread = first_unread_name_in_truncated_folder(question, truncated_folders, read_files);
            if (unread.empty()) return with_trace(response.text, ran);
            // The answer would be about a file CIPHER has not shown the model, so it is not accepted.
            // A correction needs a later round in which a tool may still run; the last round never runs one.
            const bool correction_fits = round + 1 < kMaxModelRounds;
            if (!correction_fits || ++unverified_answers >= kMaxUnverifiedAnswers) {
                return "Not verified: the question asks about " + unread + ", which was never read.";
            }
            results.push_back("Observation: the question asks about " + unread + ", which you have not read yet. " +
                              "Reply with exactly this line and nothing else: TOOL_CALL: filesystem.read " + unread);
            continue;
        }

        std::string tool_id;
        std::string argument;
        const bool parsed = parse_tool_request(reply, tool_id, argument);
        if (parsed && std::find(offered_.begin(), offered_.end(), tool_id) == offered_.end()) {
            return stop_with_ran("The model asked for tool '" + tool_id + "', which is not offered.", ran);
        }
        // A malformed request ran nothing, so the model gets a correction, within the same failure budget as refusals.
        if (!parsed || !argument_fits(tool_id, argument)) {
            if (++failures >= kMaxToolFailures) return stop_with_ran("The model's tool request was malformed.", ran);
            results.push_back(kMalformedObservation);
            continue;
        }
        if (round == kMaxModelRounds) return round_limit_answer(ran);

        // Ping-pong: A,B,A,B adds nothing new, so the turn ends before the round cap.
        const std::string call_key = tool_id + " " + argument;
        requested.push_back(call_key);
        const std::size_t n = requested.size();
        if (n >= 4 && requested[n - 1] == requested[n - 3] && requested[n - 2] == requested[n - 4] &&
            requested[n - 1] != requested[n - 2]) {
            return stop_with_ran("The model is alternating between the same tool calls.", ran);
        }

        // The same call twice adds nothing: no second confirmation, no second run.
        if (seen_calls.count(call_key) != 0) {
            results.push_back("Note: '" + call_key + "' was already run and its result is above. Use it or answer.");
            continue;
        }

        // Policy first, so a Block-tier tool is refused without asking the owner.
        const ToolDefinition* definition = registry_.find(tool_id);
        // The tool resolves the untrusted argument first, so the owner confirms the real target, not the model's text.
        std::string target;
        if (definition->resolve_target) {
            try {
                target = definition->resolve_target(argument);
            } catch (const std::exception& error) {
                // Nothing ran, so the model may see the reason and correct itself, a bounded number of times.
                const std::string refusal = std::string("Denied: ") + error.what();
                if (++failures >= kMaxToolFailures) return stop_with_ran(refusal, ran);
                results.push_back("Tool " + tool_id + " was not run. " + refusal);
                continue;
            }
        }
        const ActionDescriptor action{tool_id, target, definition->category, definition->default_tier};
        if (registry_.policy().evaluate(action) == RiskTier::Block) {
            return stop_with_ran("Denied by permission policy (block): " + tool_id + ".", ran);
        }

        // Every model-originated call needs an owner "yes", even for Safe-tier tools.
        if (!confirm_ || !confirm_(tool_id, definition->description, target)) {
            return stop_with_ran("Owner confirmation was not given: " + tool_id + ".", ran);
        }

        // invoke() resolves and checks the argument again, so a file swapped after the prompt is still caught.
        const ToolResult result = registry_.invoke(tool_id, "", argument, CallOrigin::Model);
        if (!result.executed) {
            // Offered tools are read-only, so reporting the failure and letting the model try another call is safe.
            if (++failures >= kMaxToolFailures) return result.output;
            results.push_back("Tool " + tool_id + " failed: " + result.output);
            continue;
        }
        if (result.output.size() > kMaxToolOutputBytes) {
            return "Output of '" + tool_id + "' is larger than " + std::to_string(kMaxToolOutputBytes) +
                   " bytes and was not sent to the model.";
        }
        seen_calls.insert(call_key);
        if (tool_id == "filesystem.list") add_listed_files(argument, result.output, listed_files, truncated_folders);
        if (tool_id == "filesystem.read") read_files.insert(argument);
        ran.push_back(argument.empty() ? tool_id : tool_id + " " + argument);
        // No progress: different calls keep returning the same output.
        same_output_streak = (result.output == last_output) ? same_output_streak + 1 : 1;
        last_output = result.output;
        if (same_output_streak >= kNoProgressResults) {
            return stop_with_ran("The tool calls are making no progress: the same result came back repeatedly.", ran);
        }
        // An empty result is a successful run but not evidence of anything; say so.
        results.push_back(result.output.empty()
                              ? "Tool result for " + tool_id + ": (empty output; this confirms nothing)"
                              : "Tool result for " + tool_id + ":\n" + result.output);
    }
    return round_limit_answer(ran);
}

} // namespace cipher

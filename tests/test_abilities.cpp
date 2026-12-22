#include "cipher/abilities.hpp"
#include "cipher/memory_commands.hpp"
#include "cipher/reminders.hpp"
#include "cipher/serve_mode.hpp"
#include "cipher/system_status.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
int g_passes = 0;

void check(bool condition, const std::string& name) {
    if (condition) {
        std::cout << "PASS: " << name << '\n';
        ++g_passes;
    } else {
        std::cerr << "FAIL: " << name << '\n';
        ++g_failures;
    }
}

bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

fs::path fresh_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / ("cipher_abilities_" + name);
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void write_file(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

std::string ask(const cipher::AbilityContext& ctx, const std::string& text, bool* handled = nullptr) {
    std::string reply;
    const bool h = cipher::handle_ability(ctx, text, reply);
    if (handled) *handled = h;
    return reply;
}

void test_unrelated_text_is_not_an_intent() {
    cipher::AbilityContext ctx;
    bool handled = true;
    ask(ctx, "explain photosynthesis", &handled);
    check(!handled, "plain question falls through to the model");
}

void test_time_and_date() {
    cipher::AbilityContext ctx;
    bool handled = false;
    check(contains(ask(ctx, "What time is it?", &handled), "It's") && handled, "time answered locally");
    check(contains(ask(ctx, "what's the date today", &handled), "Today is") && handled, "date answered locally");
}

void test_memory_round_trip() {
    const fs::path dir = fresh_dir("memory");
    cipher::MemoryCommands memory((dir / "memory.json").string());
    memory.open();
    cipher::AbilityContext ctx;
    ctx.memory = &memory;
    check(contains(ask(ctx, "Remember that my parking spot is level 3"), "remember"), "remember stores");
    const std::string recalled = ask(ctx, "what do you remember about parking?");
    check(contains(recalled, "level 3"), "recall finds the fact");
    check(contains(cipher::ability_memory_context(&memory, "where is my parking spot"), "level 3"),
          "relevant memory reaches the prompt");
    check(cipher::ability_memory_context(&memory, "tell me a joke").empty(), "unrelated prompt gets no memory");
    check(contains(ask(ctx, "forget parking"), "Forgot"), "forget removes a single match");
    check(contains(ask(ctx, "what do you remember about parking"), "don't remember"), "forgotten fact is gone");
    memory.execute("remember tutor_s1_topic parking tutor injected");
    check(!contains(cipher::ability_memory_context(&memory, "where is my parking spot"), "injected"),
          "tutor_ session state is never injected as an owner fact");
    fs::remove_all(dir);
}

void test_forget_refuses_ambiguous_match() {
    const fs::path dir = fresh_dir("forget");
    cipher::MemoryCommands memory((dir / "memory.json").string());
    memory.open();
    cipher::AbilityContext ctx;
    ctx.memory = &memory;
    ask(ctx, "remember that the car is blue");
    ask(ctx, "remember that the car key is in the drawer");
    check(contains(ask(ctx, "forget car"), "more specific"), "ambiguous forget deletes nothing");
    check(contains(ask(ctx, "what do you remember about car"), "blue"), "both facts survive");
    fs::remove_all(dir);
}

void test_memory_share_deny_keeps_prompt_clean() {
    const fs::path dir = fresh_dir("deny");
    cipher::PermissionPolicy policy;
    policy.add_blacklist_pattern("share *");
    cipher::MemoryCommands memory((dir / "memory.json").string(), policy);
    memory.open();
    memory.execute("remember car-colour the car is blue");
    check(cipher::ability_memory_context(&memory, "what colour is the car").empty(), "share deny blocks prompt injection");
    fs::remove_all(dir);
}

void test_notes_take_and_read() {
    const fs::path dir = fresh_dir("notes");
    cipher::AbilityContext ctx;
    ctx.notes_dir = dir.string();
    check(contains(ask(ctx, "take a note buy oat milk and api_key = sk-abcdefghijklmnopqrstuvwx"), "Noted"),
          "take a note writes");
    const std::string read = ask(ctx, "read my notes about oat milk");
    check(contains(read, "oat milk"), "read my notes finds it");
    check(!contains(read, "sk-abcdefghijklmnopqrstuvwx"), "note secrets are redacted");
    check(contains(ask(ctx, "read my notes about zebras"), "no note"), "missing topic says so");
    cipher::AbilityContext off;
    check(contains(ask(off, "take a note hi"), "notes_dir"), "notes off fails closed");
    fs::remove_all(dir);
}

void test_read_file_is_confined_and_redacted() {
    const fs::path root = fresh_dir("files");
    fs::create_directories(root / "docs");
    write_file(root / "docs" / "plan.txt", "Ship on Friday. password = hunter22");
    write_file(root.parent_path() / "cipher_abilities_outside.txt", "outside secret");
    cipher::AbilityContext ctx;
    ctx.files_dir = (root / "docs").string();
    ctx.max_reply_bytes = 600;
    const std::string body = ask(ctx, "read file plan.txt");
    check(contains(body, "Ship on Friday"), "read file returns content");
    check(!contains(body, "hunter22"), "read file redacts secrets");
    check(!contains(ask(ctx, "read file ../../cipher_abilities_outside.txt"), "outside secret"), "escape is refused");
    check(contains(ask(ctx, "read file missing.txt"), "can't read"), "missing file fails closed");
    write_file(root / "docs" / "big.txt", std::string(70 * 1024, 'a'));
    check(contains(ask(ctx, "read file big.txt"), "can't read"), "oversize file refused");
    write_file(root / "docs" / "cipher.conf", "frontier_model = secret-config");
    ctx.other_private_files = {(root / "docs" / "cipher.conf").string(), (root / "docs" / "cipher.log").string()};
    check(!contains(ask(ctx, "read file cipher.conf"), "secret-config"), "read file refuses other private files");
    check(contains(ask(ctx, "read file plan.txt"), "Ship on Friday"), "other private files do not block normal files");
    cipher::AbilityContext off;
    check(contains(ask(off, "read file plan.txt"), "cipher_files_dir"), "read file off fails closed");
    fs::remove(root.parent_path() / "cipher_abilities_outside.txt");
    fs::remove_all(root);
}

void test_serve_answers_intents_without_backend() {
    cipher::ServeOptions options;
    options.abilities = true;
    std::istringstream in("{\"id\":\"1\",\"text\":\"what time is it\"}\n{\"id\":\"2\",\"text\":\"hello\"}\n");
    std::ostringstream out;
    cipher::run_serve(nullptr, in, out, 30.0, options);
    std::istringstream lines(out.str());
    std::string first, second;
    std::getline(lines, first);
    std::getline(lines, second);
    const auto a = nlohmann::json::parse(first, nullptr, false);
    const auto b = nlohmann::json::parse(second, nullptr, false);
    check(a.is_object() && a["status"] == "ok" && contains(a["text"].get<std::string>(), "It's"),
          "serve answers time with no model");
    check(b.is_object() && b["status"] == "backend_unavailable", "other text still needs the model");

    cipher::ServeOptions off;
    std::istringstream in2("{\"id\":\"1\",\"text\":\"what time is it\"}\n");
    std::ostringstream out2;
    cipher::run_serve(nullptr, in2, out2, 30.0, off);
    check(contains(out2.str(), "backend_unavailable"), "abilities stay off unless opted in");
}

void test_system_status() {
    cipher::SystemStatus s;
    s.memory_total_bytes = 16ull << 30;
    s.memory_used_bytes = 8ull << 30;
    s.battery_percent = 80;
    s.charging = true;
    s.disk_free_bytes = 100ull << 30;
    check(contains(cipher::format_system_status(s, "how much memory"), "8.0 of 16.0 gigabytes used, 50 percent"),
          "status formats memory");
    check(contains(cipher::format_system_status(s, "battery"), "80 percent, charging"), "status formats battery");
    check(contains(cipher::format_system_status(s, "disk space"), "100.0 gigabytes free"), "status formats disk");
    s.battery_percent = -1;
    const std::string all = cipher::format_system_status(s, "system status");
    check(contains(all, "Battery is not available") && contains(all, "Memory:") && contains(all, "Disk:"),
          "status without battery");
    cipher::AbilityContext ctx;
    bool handled = false;
    ask(ctx, "System status", &handled);
    check(handled, "system status is a local intent");
    ask(ctx, "explain what a lithium battery is made of and how the chemistry works in detail", &handled);
    check(!handled, "long battery question goes to the model");
}

void test_reminders() {
    const fs::path dir = fresh_dir("reminders");
    const std::string file = (dir / "reminders.txt").string();
    std::time_t clock = 1000000;
    cipher::AbilityContext ctx;
    ctx.reminders_file = file;
    ctx.now = [&] { return clock; };
    bool handled = false;
    check(contains(ask(ctx, "Remind me in 10 minutes to call mum.", &handled), "remind you in 10 minutes to call mum") && handled,
          "reminder added");
    ask(ctx, "remind me in an hour to stretch", &handled);
    check(contains(ask(ctx, "list reminders"), "2 reminders"), "reminders listed");
    check(ask(ctx, cipher::kDueRemindersUtterance).empty(), "nothing due yet");
    clock += 601;
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: call mum.", "due reminder handed out once");
    check(ask(ctx, cipher::kDueRemindersUtterance).empty() && contains(ask(ctx, "list reminders"), "1 reminder."),
          "due reminder is removed, later one kept");
    ask(ctx, "remind me in 99999999 hours to never", &handled);
    check(!handled, "absurd delay falls through");
    ask(ctx, "remind me in 5 minutes to " + std::string(500, 'x'), &handled);
    clock += 301;
    check(ask(ctx, cipher::kDueRemindersUtterance).size() < 260, "reminder text is capped");
    cipher::AbilityContext off;
    check(contains(ask(off, "remind me in 5 minutes to x"), "cipher_reminders_file"), "reminders off says how to enable");
    check(ask(off, cipher::kDueRemindersUtterance).empty(), "poll with reminders off is empty");
}

void test_spoken_wording() {
    const fs::path dir = fresh_dir("wording");
    cipher::MemoryCommands memory((dir / "memory.json").string());
    memory.open();
    cipher::AbilityContext ctx;
    ctx.memory = &memory;
    ctx.reminders_file = (dir / "reminders.txt").string();
    std::time_t now = 1000000;
    ctx.now = [&now] { return now; };
    bool handled = false;
    for (const char* q : {"What's on today?", "what is on today", "what's on tomorrow", "What is on tomorrow?"}) {
        check(contains(ask(ctx, q, &handled), "Calendar is off") && handled, "short calendar phrasing is local");
    }
    check(ask(ctx, "Can you set a timer for five minutes?", &handled) == "OK, timer set for five minutes." && handled,
          "spoken timer is set");
    ask(ctx, "please set timer for 1 hour please.", &handled);
    check(handled && contains(ask(ctx, "list reminders"), "2 reminders"), "polite timer is set");
    check(contains(ask(ctx, "remind me in ten minutes to stretch"), "in ten minutes"), "number words in reminders");
    check(contains(ask(ctx, "set a timer for a while", &handled), "set a timer for 5 minutes") && handled,
          "unclear timer never reaches the model");
    now += 300;
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: your five minutes timer is up.", "timer fires");
    ask(ctx, "when is my exam?", &handled);
    check(!handled, "unknown 'when is my' goes to the model");
    ask(ctx, "remember that my exam is on Friday", &handled);
    check(contains(ask(ctx, "When is my exam?", &handled), "my exam is on Friday") && handled, "exam answered from memory");
}

void test_clock_time_reminders() {
    const fs::path dir = fresh_dir("clock_reminders");
    const std::string file = (dir / "reminders.txt").string();
    std::tm base{};
    base.tm_year = 2026 - 1900;
    base.tm_mon = 5; // June (no DST transition around June 15)
    base.tm_mday = 15;
    base.tm_hour = 14;
    base.tm_min = 0;
    base.tm_sec = 0;
    base.tm_isdst = -1;
    std::time_t clock = std::mktime(&base);
    cipher::AbilityContext ctx;
    ctx.reminders_file = file;
    ctx.now = [&] { return clock; };

    bool handled = false;
    check(ask(ctx, "Remind me at 5pm to call mum.", &handled) == "OK, I'll remind you at 17:00 to call mum." && handled,
          "5pm reminder accepted");
    check(ask(ctx, "remind me at 5:30 pm to cook", &handled) == "OK, I'll remind you at 17:30 to cook." && handled,
          "5:30 pm reminder accepted");
    check(ask(ctx, "remind me at 18:15 to eat", &handled) == "OK, I'll remind you at 18:15 to eat." && handled,
          "24h reminder accepted");
    // 9am is already past at 14:00 -> next occurrence is tomorrow 09:00
    check(ask(ctx, "remind me at 9am to stretch", &handled) == "OK, I'll remind you at 09:00 to stretch." && handled,
          "past clock time schedules next day");
    // Exact current time (14:00) also schedules next day
    check(ask(ctx, "remind me at 14:00 to check in", &handled) == "OK, I'll remind you at 14:00 to check in." && handled,
          "exact current time schedules next day");

    clock += 2 * 3600 + 59 * 60; // 16:59
    check(ask(ctx, cipher::kDueRemindersUtterance).empty(), "5pm reminder not due at 16:59");
    clock += 60; // 17:00
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: call mum.", "5pm reminder due at 17:00");
    clock += 30 * 60; // 17:30
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: cook.", "5:30 pm reminder due at 17:30");
    clock += 45 * 60; // 18:15
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: eat.", "18:15 reminder due at 18:15");

    // Advance to next day 08:59 -> 9am reminder not due yet; 09:00 -> due
    clock += 14 * 3600 + 44 * 60; // 08:59 next day
    check(ask(ctx, cipher::kDueRemindersUtterance).empty(), "next-day 9am reminder not due at 08:59");
    clock += 60; // 09:00 next day
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: stretch.", "next-day 9am reminder due at 09:00");
    clock += 5 * 3600; // 14:00 next day
    check(ask(ctx, cipher::kDueRemindersUtterance) == "Reminder: check in.", "next-day 14:00 reminder due at 14:00");

    // Invalid clock times fall through
    for (const char* bad : {"remind me at 25:00 to x", "remind me at 13pm to x", "remind me at 5 to x",
                            "remind me at 12:60pm to x", "remind me at 5pm to   "}) {
        ask(ctx, bad, &handled);
        check(!handled, std::string("invalid clock time falls through: ") + bad);
    }

    // 12am / 12pm edge cases
    check(ask(ctx, "remind me at 12am to sleep", &handled) == "OK, I'll remind you at 00:00 to sleep." && handled,
          "12am maps to 00:00");
    check(ask(ctx, "remind me at 12pm to lunch", &handled) == "OK, I'll remind you at 12:00 to lunch." && handled,
          "12pm maps to 12:00");

    fs::remove_all(dir);
}

void test_apps() {
    const fs::path dir = fresh_dir("apps");
    const std::string file = (dir / "apps.txt").string();
    write_file(file, "# my apps\nNotepad = C:/Windows/notepad.exe\nDocs = https://example.com/docs\n");
    std::vector<std::string> launched;
    cipher::AbilityContext ctx;
    ctx.apps_file = file;
    ctx.launcher = [&](const std::string& t) { launched.push_back(t); return t.find("fail") == std::string::npos; };
    bool handled = false;
    check(ask(ctx, "Open notepad.", &handled) == "Opening notepad." && handled && launched.size() == 1 &&
              launched[0] == "C:/Windows/notepad.exe",
          "open launches the listed target");
    check(contains(ask(ctx, "launch DOCS"), "Opening") && launched.back() == "https://example.com/docs", "case-insensitive match");
    const std::size_t before = launched.size();
    check(contains(ask(ctx, "open note"), "don't have note") && contains(ask(ctx, "start c:/windows/notepad.exe"), "don't have") &&
              launched.size() == before,
          "no fuzzy match, no path or command from the utterance");
    const std::string longname(200, 'z');
    check(ask(ctx, "open " + longname).size() < 100, "echoed name is capped");
    write_file(file, "bad = fail.exe\n");
    check(contains(ask(ctx, "open bad"), "Couldn't open bad"), "launch failure reported");
    cipher::AbilityContext off;
    ask(off, "open notepad", &handled);
    check(!handled, "apps off falls through to the model");
}

void test_web_search() {
    std::string seen_url;
    cipher::AbilityContext ctx;
    ctx.web_search_url = "https://wiki.test/api?srsearch={query}";
    ctx.fetcher = [&](const std::string& url, std::string& body) {
        seen_url = url;
        body = R"({"query":{"search":[
          {"title":"Ada Lovelace","snippet":"English <span class=\"searchmatch\">mathematician</span> &amp; writer, &quot;first&quot; programmer&#39;s"},
          {"title":"Ada &amp; Co","snippet":""},{"title":"Third","snippet":"3"},{"title":"Fourth","snippet":"4"}]}})";
        return true;
    };
    bool handled = false;
    const std::string reply = ask(ctx, "Search the web for Ada Lovelace?", &handled);
    check(handled && seen_url == "https://wiki.test/api?srsearch=Ada%20Lovelace", "query is percent-encoded, placeholder filled");
    check(contains(reply, "Ada Lovelace: English mathematician & writer, \"first\" programmer's") && !contains(reply, "<span") &&
              contains(reply, "\nAda & Co\n") && contains(reply, "Third") && !contains(reply, "Fourth"),
          "tags stripped, entities decoded, top 3 only");
    ask(ctx, "look up a&b/c \xC3\xA9", &handled);
    check(handled && seen_url == "https://wiki.test/api?srsearch=a%26b%2Fc%20%C3%A9", "everything but unreserved is encoded");
    ask(ctx, "search for " + std::string(500, 'q'), &handled);
    check(seen_url.size() < 40 + 200, "query is capped");
    for (const char* other : {"what is a search engine", "search", "searching for love", "look up"}) {
        ask(ctx, other, &handled);
        check(!handled, std::string("not a search: ") + other);
    }
    ctx.max_reply_bytes = 30;
    const std::string capped = ask(ctx, "search for ada");
    check(capped.size() <= 33 && !contains(capped, "Ada Lovelace: English math"),
          "reply is capped at word boundary rather than mid-word");
    ctx.fetcher = [](const std::string&, std::string& body) {
        body = R"({"query":{"search":[{"title":"Ada","snippet":"First sentence. Second sentence is much longer than cap."}]}})";
        return true;
    };
    ctx.max_reply_bytes = 35;
    check(ask(ctx, "search for ada") == "Ada: First sentence.", "reply stops at sentence end before cap");
    ctx.fetcher = [](const std::string&, std::string&) { return false; };
    check(contains(ask(ctx, "search for ada"), "couldn't reach"), "fetch failure is friendly");
    ctx.fetcher = [](const std::string&, std::string& body) { body = "<html>SECRET</html>"; return true; };
    const std::string bad = ask(ctx, "search for ada");
    check(contains(bad, "couldn't read") && !contains(bad, "SECRET"), "unparsable answer is not echoed");
    cipher::AbilityContext off;
    off.fetcher = ctx.fetcher;
    ask(off, "search for ada", &handled);
    check(!handled, "web search off falls through to the model");
}

void test_calendar_ics() {
    const fs::path root = fresh_dir("calendar");
    const fs::path ics = root / "cal.ics";

    std::tm base_tm{};
    base_tm.tm_year = 2026 - 1900;
    base_tm.tm_mon = 11; // December
    base_tm.tm_mday = 20;
    base_tm.tm_hour = 10;
    base_tm.tm_min = 0;
    base_tm.tm_sec = 0;
    base_tm.tm_isdst = -1;
    const std::time_t now = std::mktime(&base_tm);

    cipher::AbilityContext off;
    off.now = [now]() { return now; };
    check(contains(ask(off, "what's on my calendar today?"), "Calendar is off"),
          "empty cipher_calendar_file reports off");

    cipher::AbilityContext ctx;
    ctx.now = [now]() { return now; };
    ctx.calendar_file = ics.string();
    check(contains(ask(ctx, "what's on my calendar today?"), "couldn't read"),
          "missing calendar file is friendly");

    {
        std::ofstream out(ics, std::ios::binary);
        out << "BEGIN:VCALENDAR\r\n"
               "VERSION:2.0\r\n"
               "BEGIN:VEVENT\r\n"
               "DTSTART;VALUE=DATE:20261220\r\n"
               "SUMMARY:Winter\\, Solstice\r\n"
               "END:VEVENT\r\n"
               "BEGIN:VEVENT\r\n"
               "DTSTART:20261220T090000\r\n"
               "DTEND:20261220T093000\r\n"
               "SUMMARY:Morning Standup\r\n"
               "END:VEVENT\r\n"
               "BEGIN:VEVENT\r\n"
               "DTSTART;TZID=Local:20261220T143000\r\n"
               "DTEND:20261220T153000\r\n"
               "SUMMARY:Design\r\n"
               " Review\r\n"
               "END:VEVENT\r\n"
               "BEGIN:VEVENT\r\n"
               "DTSTART:20261221T110000\r\n"
               "SUMMARY:Dentist sk-1234567890abcdef1234567890\r\n"
               "END:VEVENT\r\n"
               "END:VCALENDAR\r\n";
    }

    const std::string today = ask(ctx, "What's on my calendar today?");
    check(contains(today, "all day: Winter, Solstice") && contains(today, "09:00 Morning Standup") &&
              contains(today, "14:30 DesignReview") && !contains(today, "Dentist"),
          "today lists all-day + timed events with unescaping and unfolding");
    check(today.find("all day:") < today.find("09:00") && today.find("09:00") < today.find("14:30"),
          "today sorts all-day first then chronological");

    const std::string tmrw = ask(ctx, "what is on my calendar tomorrow");
    check(contains(tmrw, "11:00 Dentist") && !contains(tmrw, "sk-1234567890"),
          "tomorrow shows tomorrow's event with secrets redacted");

    const std::string next = ask(ctx, "what's my next event?");
    check(contains(next, "2026-12-20 14:30 DesignReview") && !contains(next, "Morning Standup"),
          "next event skips past events and picks earliest upcoming");

    std::tm future_tm = base_tm;
    future_tm.tm_mday = 25;
    const std::time_t future = std::mktime(&future_tm);
    ctx.now = [future]() { return future; };
    check(contains(ask(ctx, "what's on my calendar"), "nothing on your calendar today"),
          "empty day reports nothing on calendar");
    check(contains(ask(ctx, "next event"), "no upcoming events"),
          "no future events reports none");

    fs::remove_all(root);
}

} // namespace

int main() {
    test_unrelated_text_is_not_an_intent();
    test_time_and_date();
    test_memory_round_trip();
    test_forget_refuses_ambiguous_match();
    test_memory_share_deny_keeps_prompt_clean();
    test_notes_take_and_read();
    test_read_file_is_confined_and_redacted();
    test_serve_answers_intents_without_backend();
    test_system_status();
    test_reminders();
    test_spoken_wording();
    test_clock_time_reminders();
    test_apps();
    test_web_search();
    test_calendar_ics();
    std::cout << "\n" << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}

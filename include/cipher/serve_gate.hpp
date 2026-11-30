#ifndef CIPHER_SERVE_GATE_HPP
#define CIPHER_SERVE_GATE_HPP

#include <atomic>

namespace cipher {

// One backend request in flight at a time. try-acquire; released on destruction.
// shortcut: process-wide flag, not per backend; fine while serve runs one loop per process.
class ServeGate {
public:
    ServeGate() : held_(!in_flight().exchange(true)) {}
    ~ServeGate() { if (held_) in_flight().store(false); }
    ServeGate(const ServeGate&) = delete;
    ServeGate& operator=(const ServeGate&) = delete;
    bool acquired() const { return held_; }

private:
    static std::atomic<bool>& in_flight() {
        static std::atomic<bool> flag{false};
        return flag;
    }
    bool held_;
};

} // namespace cipher

#endif // CIPHER_SERVE_GATE_HPP

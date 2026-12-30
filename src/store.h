#pragma once
#include "settings.h"
#include <mutex>

// The settings, shared by every TV's worker and the window.
class Store {
public:
    void open(const std::wstring& file) { std::lock_guard g(m_); file_ = file; s_.load(file); }
    template <class F> auto with(F f) { std::lock_guard g(m_); return f(s_); }
    bool save() { std::lock_guard g(m_); return s_.save(file_); }
private:
    std::mutex m_;   // may be taken while a player's own lock is held, never the other way round
    Settings s_;
    std::wstring file_;
};

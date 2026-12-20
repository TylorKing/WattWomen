// Number and time texts shared by the readouts, traces and statistics.
#pragma once

#include <windows.h>

#include <cmath>
#include <ctime>
#include <format>
#include <string>

namespace um::ui {

inline std::wstring number(double v, int places) {
    return std::isnan(v) ? std::wstring(L"\u2014") : std::format(L"{:.{}f}", v, places);
}

// "14:05:09"
inline std::wstring clock_time(double seconds) {
    const auto t = static_cast<std::time_t>(std::llround(seconds));
    std::tm local{};
    localtime_s(&local, &t);
    return std::format(L"{:02}:{:02}:{:02}", local.tm_hour, local.tm_min, local.tm_sec);
}

// "45 s", "12 min 05 s", "3 h 20 min"
inline std::wstring length(double seconds) {
    const long long s = std::llround(seconds);
    if (s < 60) return std::format(L"{} s", s);
    if (s < 3600) return std::format(L"{} min {:02} s", s / 60, s % 60);
    return std::format(L"{} h {:02} min", s / 3600, s / 60 % 60);
}

// Notes and names are kept as UTF-8; Windows wants UTF-16.
inline std::wstring from_utf8(const std::string& text) {
    const int size = static_cast<int>(text.size());
    std::wstring wide(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), size, wide.data(), static_cast<int>(wide.size()));
    return wide;
}

inline std::string to_utf8(const std::wstring& text) {
    const int size = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
    std::string narrow(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), size, narrow.data(), bytes, nullptr, nullptr);
    return narrow;
}

}  // namespace um::ui

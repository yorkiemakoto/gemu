#pragma once
#include <gemu/profile.hpp>
#include <charconv>
#include <stdexcept>

struct ProfileOptions {
    const char *summary = nullptr, *events = nullptr;
    uint32_t size = 64;
    bool configured = false;

    bool parse(std::string_view flag, const char *value) {
        if (flag == "--profile" && !summary) summary = value;
        else if (flag == "--events" && !events) events = value;
        else if (flag == "--line-size" && !configured) {
            configured = true;
            const char *end = value + std::string_view(value).size();
            auto r = std::from_chars(value, end, size);
            if (r.ec != std::errc{} || r.ptr != end) throw std::runtime_error("invalid line size");
        } else return false;
        return true;
    }

    std::unique_ptr<gemu::v3d::Profiler> open() const {
        if (configured && !summary) throw std::runtime_error("--line-size requires --profile");
        if (!summary && !events) return {};
        return std::make_unique<gemu::v3d::Profiler>(summary, events, size);
    }
};

#include "ircbot/features.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <system_error>
#include <utility>

#include "ircbot/message.hpp"

namespace ircbot {
char FoldCase(char ch, CaseMapping mapping) {
    if (ch >= 'A' && ch <= 'Z') {
        return static_cast<char>(ch + ('a' - 'A'));
    }
    if (mapping != CaseMapping::kAscii) {
        switch (ch) {
        case '[':
            return '{';
        case ']':
            return '}';
        case '\\':
            return '|';
        case '^':
            return mapping == CaseMapping::kRfc1459 ? '~' : ch;
        default:
            break;
        }
    }
    return ch;
}

bool Equals(std::string_view left, std::string_view right, CaseMapping mapping) {
    auto fold = [mapping](char ch) { return FoldCase(ch, mapping); };
    return std::ranges::equal(left, right, {}, fold, fold);
}

namespace {
// In an ISUPPORT string value, \x20, \x5C, and \x3D encode space, backslash, and '='.
// For example, DecodeFeatureValue(R"(a\x20b)") returns "a b"; unknown escapes are preserved.
std::string DecodeFeatureValue(std::string_view value) {
    std::string result;
    result.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && value.size() - i >= 4 && value[i + 1] == 'x') {
            const auto code = value.substr(i + 2, 2);
            if (code == "20" || code == "5C" || code == "5c" || code == "3D" || code == "3d") {
                result += code == "20" ? ' ' : (code == "5C" || code == "5c" ? '\\' : '=');
                i += 3;
                continue;
            }
        }
        result += value[i];
    }
    return result;
}

// NOLINTNEXTLINE
std::size_t PositiveOr(std::string_view text, std::size_t fallback, std::size_t maximum) {
    if (text.empty()) {
        return fallback;
    }

    std::size_t number = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, number); // NOLINT
    if (parsed.ec != std::errc{} || parsed.ptr != end || number == 0) {
        return fallback;
    }
    return std::min(number, maximum);
}

template <typename T>
bool Update(T& current, T next) {
    if (current == next) {
        return false;
    }
    current = std::move(next);
    return true;
}
} // namespace

// NOLINTNEXTLINE
bool ServerFeatures::ApplyKnownFeature(std::string_view name, std::string_view value,
                                       bool removed) {
    if (name == "CASEMAPPING") {
        if (removed || value == "rfc1459") {
            return Update(casemapping_, kDefaultCaseMapping);
        }
        if (value == "ascii") {
            return Update(casemapping_, CaseMapping::kAscii);
        }
        if (value == "rfc1459-strict" || value == "strict-rfc1459") {
            return Update(casemapping_, CaseMapping::kStrictRfc1459);
        }
    } else if (name == "NICKLEN") {
        return Update(nick_length_, removed ? kDefaultNickLength
                                            : PositiveOr(value, nick_length_,
                                                         std::numeric_limits<std::size_t>::max()));
    } else if (name == "CHANTYPES") {
        return Update(channel_types_,
                      removed ? std::string(kDefaultChannelTypes) : DecodeFeatureValue(value));
    } else if (name == "STATUSMSG") {
        return Update(status_prefixes_, DecodeFeatureValue(value));
    } else if (name == "USERLEN") {
        return Update(user_length_, PositiveOr(value, kDefaultUserLength, 510));
    } else if (name == "HOSTLEN") {
        return Update(host_length_, PositiveOr(value, kDefaultHostLength, 510));
    }
    return false;
}

bool ServerFeatures::Observe(const MessageView& message) {
    // A 005 reply updates this connection's existing features. Servers may spread them over
    // several replies, so a name omitted from this message keeps its previous value.
    if (!IsCommand(message, "005") || message.params.size() < 3) {
        return false;
    }
    bool changed = false;
    // In ":s 005 bot NICKLEN=16 WHOX :are supported", only "NICKLEN=16" and "WHOX" are tokens.
    for (std::size_t i = 1; i + 1 < message.params.size(); ++i) {
        auto token = message.params[i];
        if (token.size() > 510) {
            continue;
        }
        // KEY and KEY=value advertise a feature; -KEY withdraws it. A withdrawal has no value.
        const bool removed = token.starts_with('-');
        if (removed) {
            token.remove_prefix(1);
        }
        const auto equal = token.find('=');
        const auto feat = token.substr(0, equal);
        if (removed && equal != token.npos) {
            continue;
        }
        const auto value = equal == token.npos ? std::string_view{} : token.substr(equal + 1);
        changed |= ApplyKnownFeature(feat, value, removed);
    }
    return changed;
}
} // namespace ircbot

#ifndef IRCBOT_FEATURES_HPP_
#define IRCBOT_FEATURES_HPP_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ircbot {
struct MessageView;

enum class CaseMapping : std::uint8_t {
    kAscii,
    kRfc1459,
    kStrictRfc1459,
};

/// For example, FoldCase('[', kRfc1459) returns '{', but kAscii leaves '[' unchanged.
char FoldCase(char ch, CaseMapping mapping);

/// For example, Equals("Bot[", "bot{", kRfc1459) is true; kAscii makes it false.
bool Equals(std::string_view left, std::string_view right, CaseMapping mapping);

class ServerFeatures {
public:
    static constexpr auto kDefaultCaseMapping = CaseMapping::kRfc1459;
    static constexpr std::size_t kDefaultNickLength = 9;
    static constexpr std::string_view kDefaultChannelTypes = "#&";
    static constexpr std::size_t kDefaultUserLength = 32;
    static constexpr std::size_t kDefaultHostLength = 255;

    CaseMapping Casemapping() const {
        return casemapping_;
    }

    std::size_t NickLength() const {
        return nick_length_;
    }

    std::string_view ChannelTypes() const {
        return channel_types_;
    }

    std::string_view StatusPrefixes() const {
        return status_prefixes_;
    }

    std::size_t UserLength() const {
        return user_length_;
    }
    std::size_t HostLength() const {
        return host_length_;
    }

    /// Return true if any supported setting changes while processing this 005 reply.
    /// For example, NICKLEN=20 sets a 20-byte limit; -NICKLEN restores the default of 9.
    bool Observe(const MessageView& message);

private:
    bool ApplyKnownFeature(std::string_view name, std::string_view value, bool removed);

    CaseMapping casemapping_ = kDefaultCaseMapping;
    std::size_t nick_length_ = kDefaultNickLength;
    std::string channel_types_{kDefaultChannelTypes};
    std::string status_prefixes_;
    std::size_t user_length_ = kDefaultUserLength;
    std::size_t host_length_ = kDefaultHostLength;
};
} // namespace ircbot

#endif // IRCBOT_FEATURES_HPP_

#include "ircbot/message.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ircbot {
namespace {
// IRC line size limits without the 2-byte CRLF terminator:
// - Traditional IRC lines are at most 512 bytes including CRLF, leaving 510 bytes for the body.
// - IRCv3 incoming tag section is up to 8191 bytes including '@' and its trailing space
//   (4096 client-tag bytes + 4095 server-tag bytes).
// - IRCv3 outgoing client tags are up to 4096 bytes including '@' and the trailing space, leaving
//   4094 bytes for the encoded key/value data itself.
constexpr std::size_t kBodyLimit = 510;
constexpr std::size_t kIncomingTagLimit = 8191;
constexpr std::size_t kOutgoingTagDataLimit = 4094;

char Lower(char ch) {
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

bool IsLetter(char ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

bool IsDigit(char ch) {
    return ch >= '0' && ch <= '9';
}

// IRC commands are either ASCII letters (e.g. "PRIVMSG") or a 3-digit server reply code ("001").
bool ValidCommand(std::string_view text) {
    return !text.empty() && (std::ranges::all_of(text, IsLetter) ||
                             (text.size() == 3 && std::ranges::all_of(text, IsDigit)));
}

// IRC lines are CRLF-framed and forbid NUL bytes; allowing them in fields would enable injection.
bool HasLineBreakOrNul(std::string_view text) {
    return text.find_first_of(std::string_view("\0\r\n", 3)) != text.npos;
}

void SkipSpaces(std::string_view& text) {
    const auto first = text.find_first_not_of(' ');
    text.remove_prefix(first == text.npos ? text.size() : first);
}

std::string_view TakeWord(std::string_view& text) {
    const auto word = text.substr(0, text.find(' '));
    text.remove_prefix(word.size());
    SkipSpaces(text);
    return word;
}

bool ValidUtf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        if (lead < 0x80) {
            continue;
        }
        unsigned count;
        unsigned point;
        unsigned minimum;
        if (lead >= 0xc2 && lead <= 0xdf) {
            count = 1;
            point = lead & 0x1f;
            minimum = 0x80;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            count = 2;
            point = lead & 0xf;
            minimum = 0x800;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            count = 3;
            point = lead & 0x7;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (text.size() - i < count) {
            return false;
        }
        while (count--) {
            const auto next = static_cast<unsigned char>(text[i++]);
            if ((next & 0xc0) != 0x80) {
                return false;
            }
            point = (point << 6) | (next & 0x3f);
        }
        if (point < minimum || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)) {
            return false;
        }
    }
    return true;
}

// IRCv3 tag key grammar: `[+][vendor/]key`.
// A leading '+' marks a client-only tag; `vendor/` is an optional hostname-style namespace
// (e.g. "+draft/reply" or "example.org/id"); the key name uses ASCII letters, digits, or '-'.
bool ValidTagKey(std::string_view key) {
    if (key.starts_with('+')) {
        key.remove_prefix(1);
    }
    const auto slash = key.find('/');
    if (slash != key.npos) {
        const auto vendor = key.substr(0, slash);
        if (vendor.empty() || !std::ranges::all_of(vendor, [](char ch) {
                return IsLetter(ch) || IsDigit(ch) || ch == '-' || ch == '.';
            })) {
            return false;
        }
        key.remove_prefix(slash + 1);
    }
    return !key.empty() && std::ranges::all_of(key, [](char ch) {
        return IsLetter(ch) || IsDigit(ch) || ch == '-';
    });
}

// IRCv3 message-tags escaping uses a custom table (not C/JSON escapes) because ';', spaces, and
// line breaks are wire delimiters: ';' -> "\:", ' ' -> "\s", '\' -> "\\", CR -> "\r", LF -> "\n".
char Escape(char ch) {
    switch (ch) {
    case ';':
        return ':';
    case ' ':
        return 's';
    case '\\':
        return '\\';
    case '\r':
        return 'r';
    case '\n':
        return 'n';
    default:
        return 0;
    }
}

std::optional<std::string> DecodeTagValue(std::string_view value) {
    std::string decoded;
    decoded.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        auto ch = value[i];
        if (ch == '\\') {
            // Per IRCv3 message-tags, a trailing lone '\' is dropped.
            if (++i == value.size()) {
                break;
            }
            switch (ch = value[i]) {
            case ':':
                ch = ';';
                break;

            case 's':
                ch = ' ';
                break;

            case 'r':
                ch = '\r';
                break;

            case 'n':
                ch = '\n';
                break;

            default:
                // Per IRCv3, any other escape (including "\\" and unknown "\x") drops the
                // backslash and keeps the literal character.
                break;
            }
        }
        decoded += ch;
    }
    // IRCv3 requires tag values to be valid UTF-8 (unlike legacy IRC message bodies, which may
    // carry arbitrary 8-bit encodings).
    return ValidUtf8(decoded) ? std::optional(std::move(decoded)) : std::nullopt;
}
} // namespace

std::string_view MessageView::Nick() const {
    return prefix.substr(0, prefix.find_first_of("!@"));
}

std::string_view MessageView::User() const {
    // Prefix format is `nick[!user][@host]`; check both '!' and '@' so a '!' after '@' is not
    // misread as a user separator.
    const auto separator = prefix.find_first_of("!@");
    if (separator == prefix.npos || prefix[separator] != '!') {
        return {};
    }
    const auto rest = prefix.substr(separator + 1);
    return rest.substr(0, rest.find('@'));
}

std::string_view MessageView::Host() const {
    const auto at = prefix.find('@');
    return at == prefix.npos ? std::string_view{} : prefix.substr(at + 1);
}

std::optional<std::string> MessageView::Tag(std::string_view key) const {
    std::optional<std::string_view> value;
    auto remaining = tags;
    while (!remaining.empty()) {
        const auto end = remaining.find(';');
        const auto item = remaining.substr(0, end);
        const auto equal = item.find('=');
        if (item.substr(0, equal) == key) {
            // Keep scanning so duplicate keys resolve to the last value per IRCv3. A bare key
            // without '=' has an empty string value (distinct from a missing tag).
            value = equal == item.npos ? std::string_view{} : item.substr(equal + 1);
        }
        remaining.remove_prefix(end == remaining.npos ? remaining.size() : end + 1);
    }
    if (!value) {
        return {};
    }
    return DecodeTagValue(*value);
}

std::expected<MessageView, ParseError> ParseMessage(std::string_view line) {
    if (line.empty()) {
        return std::unexpected(ParseError::kEmpty);
    } else if (line.size() > kBodyLimit + kIncomingTagLimit) {
        return std::unexpected(ParseError::kLineTooLong);
    } else if (HasLineBreakOrNul(line)) {
        return std::unexpected(ParseError::kInvalidCharacter);
    }

    MessageView message;
    // The first space terminates the tag section, e.g. "@a=1;b=2 ".
    if (line.starts_with('@')) {
        const auto space = line.find(' ');
        if (space == line.npos || space == 1) {
            return std::unexpected(ParseError::kInvalidTags);
        } else if (space + 1 > kIncomingTagLimit) {
            return std::unexpected(ParseError::kLineTooLong);
        }
        message.tags = line.substr(1, space - 1);
        line.remove_prefix(space + 1);
    }
    // IRCv3 bounds the optional tag section and the traditional 510-byte message body separately.
    if (line.size() > kBodyLimit) {
        return std::unexpected(ParseError::kLineTooLong);
    }

    // Tag parsing consumed one separator space; tolerate extra spaces after the tags.
    if (!message.tags.empty()) {
        SkipSpaces(line);
    }

    // A leading ':' before the command marks the optional sender prefix (e.g. ":alice!u@h" or
    // ":irc.example"), distinct from a ':' starting a trailing parameter below.
    if (line.starts_with(':')) {
        message.prefix = TakeWord(line).substr(1);
        if (message.prefix.empty()) {
            return std::unexpected(ParseError::kInvalidPrefix);
        }
    }

    if (line.empty()) {
        return std::unexpected(ParseError::kMissingCommand);
    }

    message.command = TakeWord(line);
    if (!ValidCommand(message.command)) {
        return std::unexpected(ParseError::kInvalidCommand);
    }

    while (!line.empty()) {
        // A leading ':' makes the rest of the line one final parameter, preserving spaces.
        // For example, "PRIVMSG #cpp :hello world" has params {"#cpp", "hello world"}.
        if (line.starts_with(':')) {
            message.params.push_back(line.substr(1));
            break;
        }
        message.params.push_back(TakeWord(line));
    }
    return message;
}

namespace {
std::optional<TextMessageView> AsTextMessage(const MessageView& message, std::string_view command) {
    if (!IsCommand(message, command) || message.params.size() != 2) {
        return {};
    }
    return TextMessageView{
        .sender = message.Nick(),
        .target = message.params[0],
        .text = message.params[1],
    };
}
} // namespace

std::optional<TextMessageView> AsPrivmsg(const MessageView& message) {
    return AsTextMessage(message, "PRIVMSG");
}

std::optional<TextMessageView> AsNotice(const MessageView& message) {
    return AsTextMessage(message, "NOTICE");
}

std::size_t PrivmsgTextBudget(std::string_view target, std::size_t prefix_bytes) {
    // kBodyLimit already excludes CRLF. In ":nick!u@h PRIVMSG #r :hello", the fixed overhead
    // is 12 bytes: ":" (1) before the sender, a space (1) after it, "PRIVMSG " (8), and " :" (2).
    constexpr auto available = kBodyLimit - 12;
    if (target.size() >= available || prefix_bytes >= available - target.size()) {
        return 0;
    }
    return available - target.size() - prefix_bytes;
}

std::expected<std::vector<std::string_view>, SerializeError> SplitText(std::string_view text,
                                                                       std::size_t budget) {
    if (HasLineBreakOrNul(text) || !ValidUtf8(text)) {
        return std::unexpected(SerializeError::kInvalidParameter);
    }
    std::vector<std::string_view> parts;
    while (text.size() > budget) {
        auto count = budget;
        while (count && (static_cast<unsigned char>(text[count]) & 0xc0) == 0x80) {
            --count;
        }
        if (!count) {
            return std::unexpected(SerializeError::kLineTooLong);
        }
        parts.push_back(text.substr(0, count));
        text.remove_prefix(count);
    }
    parts.push_back(text);
    return parts;
}

std::optional<MembershipView> AsMembershipChange(const MessageView& message) {
    const auto& params = message.params;
    if (params.empty() || params.front().empty()) {
        return {};
    }
    const auto actor = message.Nick();
    if (IsCommand(message, "JOIN")) {
        // Wire format: ":alice!u@h JOIN #room" (or with extended-join trailing params).
        return MembershipView{
            .change = MembershipChange::kJoin,
            .actor = actor,
            .channel = params.front(),
            .nick = actor,
            .reason = {},
        };
    } else if (IsCommand(message, "PART")) {
        // Wire format: ":alice!u@h PART #room [:reason]".
        return MembershipView{
            .change = MembershipChange::kPart,
            .actor = actor,
            .channel = params.front(),
            .nick = actor,
            .reason = params.size() > 1 ? params[1] : std::string_view{},
        };
    } else if (IsCommand(message, "KICK") && params.size() > 1) {
        // Wire format: ":op!u@h KICK #room victim [:reason]".
        return MembershipView{
            .change = MembershipChange::kKick,
            .actor = actor,
            .channel = params.front(),
            .nick = params[1],
            .reason = params.size() > 2 ? params[2] : std::string_view{},
        };
    } else if (IsCommand(message, "NICK")) {
        // Wire format: ":old!u@h NICK :new" (global rename across all channels).
        return MembershipView{
            .change = MembershipChange::kNick,
            .actor = actor,
            .channel = {},
            .nick = params.front(),
            .reason = {},
        };
    }
    return {};
}

bool IsCommand(const MessageView& message, std::string_view command) {
    return std::ranges::equal(message.command, command, {}, Lower, Lower);
}

std::expected<void, SerializeError> ValidateClientTags(const MessageView& message) {
    // Outgoing client tags must fit within 4094 data bytes (4096 with '@' and trailing space).
    // A trailing ';' leaves an empty tag name; a literal semicolon in a value is encoded as "\:".
    if (message.tags.size() > kOutgoingTagDataLimit || message.tags.ends_with(';')) {
        return std::unexpected(SerializeError::kInvalidTag);
    }

    boost::container::small_vector<std::string_view, 8> keys;
    for (auto item : message.RawTags()) {
        const auto equal = item.find('=');
        const auto key = item.substr(0, equal);
        if (!ValidTagKey(key)) {
            return std::unexpected(SerializeError::kInvalidTag);
        }
        if (equal != item.npos) {
            const auto value = item.substr(equal + 1);
            // Validate the decoded value. With no escapes, check the original bytes directly.
            if (value.contains('\\') ? !DecodeTagValue(value).has_value() : !ValidUtf8(value)) {
                return std::unexpected(SerializeError::kInvalidTag);
            }
        }
        keys.push_back(key);
    }
    std::ranges::sort(keys);
    if (std::ranges::adjacent_find(keys) != keys.end()) {
        return std::unexpected(SerializeError::kInvalidTag);
    }
    return {};
}

std::expected<std::string, SerializeError>
SerializeMessage(std::string_view command, std::span<const std::string_view> params,
                 std::span<const Tag> tags, bool force_trailing) {
    if (!ValidCommand(command)) {
        return std::unexpected(SerializeError::kInvalidCommand);
    }

    // Software SHOULD AVOID sending more than 15 parameters, as older client protocol documents
    // specified this was the maximum and some clients may have trouble reading more than this.
    // However, clients MUST parse incoming messages with any number of them.
    //
    // See https://modern.ircdocs.horse/#parameters
    if (params.size() > 15) {
        return std::unexpected(SerializeError::kTooManyParameters);
    }

    std::size_t body_size = command.size();
    if (body_size > kBodyLimit) {
        return std::unexpected(SerializeError::kLineTooLong);
    }

    bool trailing = false;
    for (std::size_t i = 0; i < params.size(); ++i) {
        const auto param = params[i];
        if (HasLineBreakOrNul(param)) {
            return std::unexpected(SerializeError::kInvalidParameter);
        }

        // Only the final parameter can use a leading ':' delimiter. It is required for an empty
        // value, a value starting with ':', or one containing a space. force_trailing also adds
        // it for a plain final word, e.g. "PRIVMSG #r :hello".
        const bool needs_colon = (force_trailing && i + 1 == params.size()) || param.empty() ||
                                 param.starts_with(':') || param.contains(' ');
        if (i + 1 != params.size() && needs_colon) {
            return std::unexpected(SerializeError::kInvalidParameter);
        }
        if (param.size() > kBodyLimit || body_size + 1 + needs_colon + param.size() > kBodyLimit) {
            return std::unexpected(SerializeError::kLineTooLong);
        }

        body_size += 1 + needs_colon + param.size();
        trailing = needs_colon;
    }

    // Count only the encoded bytes between the leading '@' and the trailing space.
    std::size_t tag_size = 0;
    for (std::size_t i = 0; i < tags.size(); ++i) {
        const auto& tag = tags[i];
        // Escaping can only increase the size, so reject oversized fields before scanning them.
        if (tag.key.size() > kOutgoingTagDataLimit || tag.value.size() > kOutgoingTagDataLimit) {
            return std::unexpected(SerializeError::kLineTooLong);
        }
        if (!ValidTagKey(tag.key) || tag.value.contains('\0') || !ValidUtf8(tag.value)) {
            return std::unexpected(SerializeError::kInvalidTag);
        }
        // Outgoing keys must be unique even when their values differ.
        for (std::size_t j = 0; j < i; ++j) {
            if (tags[j].key == tag.key) {
                return std::unexpected(SerializeError::kInvalidTag);
            }
        }
        // Each key after the first adds a ';' separator.
        tag_size += (i != 0) + tag.key.size();
        if (!tag.value.empty()) {
            // A nonempty value adds '=' followed by the value bytes.
            tag_size += 1 + tag.value.size();
            // Each escape adds one extra byte: for example, a space becomes "\s".
            tag_size += std::ranges::count_if(tag.value, [](char ch) { return Escape(ch) != 0; });
        }
        if (tag_size > kOutgoingTagDataLimit) {
            return std::unexpected(SerializeError::kLineTooLong);
        }
    }

    // Assemble the validated IRC line in wire order: optional tags, command, then parameters.
    std::string result;
    // Reserve two bytes for the CRLF appended by the writer. Tags also need '@' and a final space.
    result.reserve(body_size + 2 + (tags.empty() ? 0 : tag_size + 2));
    if (!tags.empty()) {
        result += '@';
        for (std::size_t i = 0; i < tags.size(); ++i) {
            // Separate adjacent tags, as in "@a=1;b".
            if (i) {
                result += ';';
            }
            result += tags[i].key;
            // Emit a bare key for an empty value.
            if (!tags[i].value.empty()) {
                result += '=';
                for (char ch : tags[i].value) {
                    // For example, encode a space in the value as the two bytes "\s".
                    if (char escaped = Escape(ch)) {
                        result += '\\';
                        result += escaped;
                    } else {
                        result += ch;
                    }
                }
            }
        }
        result += ' ';
    }
    result += command;
    for (std::size_t i = 0; i < params.size(); ++i) {
        result += ' ';
        // The colon marks the rest of the line as one parameter, e.g. "PRIVMSG #r :hello world".
        if (i + 1 == params.size() && trailing) {
            result += ':';
        }
        result += params[i];
    }
    return result;
}
} // namespace ircbot

#ifndef IRCBOT_MESSAGE_HPP_
#define IRCBOT_MESSAGE_HPP_

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <boost/container/small_vector.hpp>

namespace ircbot {
enum class ParseError : std::uint8_t {
    kEmpty,
    kInvalidCharacter,
    kMissingCommand,
    kInvalidCommand,
    kInvalidPrefix,
    kInvalidTags,
    kLineTooLong,
};

/// A parsed IRC line following the wire grammar:
///   [@tags] [:prefix] <command> [params...] [:trailing]
///
/// All fields borrow from the input to ParseMessage(); keep it alive and unchanged while using the
/// views. Parsed fields omit their wire delimiters (`@` before tags, `:` before prefix, and `:`
/// before a trailing parameter). Absent tags and prefixes yield empty views.
///
/// - `tags`: optional IRCv3 metadata header (semicolon-separated `key=value` or bare `key` items).
/// - `prefix`: optional sender, either a user mask `nick[!user][@host]` or a server hostname.
/// - `command`: ASCII letters (e.g. `PRIVMSG`) or a 3-digit numeric server reply (e.g. `001`).
/// - `params`: space-separated arguments; the final argument may contain spaces when prefixed by
///   `:` on the wire. The 15 inline slots cover the traditional IRC limit (RFC 2812 section 2.3);
///   incoming lines with more parameters are accepted and grow on the heap.
///
/// Examples (wire lines without CRLF):
/// - `@label=42 :alice!u@host PRIVMSG #cpp :hello world` gives tags `label=42`, prefix
///   `alice!u@host`, command `PRIVMSG`, and params `{"#cpp", "hello world"}`.
/// - `PING :abc` gives command `PING` and params `{"abc"}`; both tags and prefix are empty.
/// - `:alice!u@host JOIN #cpp` gives prefix `alice!u@host`, command `JOIN`, and params `{"#cpp"}`.
/// - `:irc.example 001 bot :Welcome to IRC` gives prefix `irc.example`, command `001`, and params
///   `{"bot", "Welcome to IRC"}`.
struct MessageView {
    std::string_view tags;
    std::string_view prefix;
    std::string_view command;
    boost::container::small_vector<std::string_view, 15> params;

    /// Extract the leading name from prefix `nick[!user][@host]`, or the server name when the
    /// prefix has no `!` or `@`. For "alice!user@host" this returns "alice"; for a server prefix
    /// "irc.example" it returns "irc.example"; a missing prefix yields an empty view.
    std::string_view Nick() const;

    /// Extract the optional `user` part from `nick!user[@host]`. For "nick!alice@host", User()
    /// returns "alice"; for "irc.example" or "nick@host", it returns an empty view.
    std::string_view User() const;

    /// Extract the optional `host` part from `nick[!user]@host`. For "nick@irc.example", Host()
    /// returns "irc.example"; for "irc.example" without `@`, it returns an empty view.
    std::string_view Host() const;

    /// Iterate over raw (unescaped) IRCv3 tag entries in wire order. For "a=one;b", RawTags()
    /// yields "a=one" and "b". Yields an empty range when `tags` is empty.
    auto RawTags() const {
        return tags | std::views::split(';') | std::views::transform([](auto item) {
                   return std::string_view(item.begin(), item.end());
               });
    }

    /// Decode an IRCv3 tag value, resolving duplicate keys to the last occurrence per the IRCv3
    /// message-tags spec. Tag values use IRCv3 escapes (e.g. `\s` -> space, `\:` -> `;`); a bare
    /// key without `=` yields an empty string. For "label=one;label=two\\swords", Tag("label")
    /// returns "two words". Missing tags and values containing invalid UTF-8 yield nullopt.
    std::optional<std::string> Tag(std::string_view key) const;
};

/// Parse one line without CRLF, retaining views into line. For example,
/// `ParseMessage(":a!u@h PRIVMSG #r :hello world")` yields params {"#r", "hello world"}.
/// The caller must keep line alive and unchanged for the lifetime of the returned views.
std::expected<MessageView, ParseError> ParseMessage(std::string_view line);

/// A chat message (`PRIVMSG` or `NOTICE`). `target` is either a channel (e.g. "#room") or a
/// recipient nickname for a direct message; `sender` comes from `MessageView::Nick()`.
struct TextMessageView {
    std::string_view sender;
    std::string_view target;
    std::string_view text;
};

/// Extract a regular chat message (`PRIVMSG`). For example, ":bot!u@h PRIVMSG #room :hello"
/// yields {"bot", "#room", "hello"}.
std::optional<TextMessageView> AsPrivmsg(const MessageView& message);

/// Extract a `NOTICE` message (used for notifications that bots should not auto-reply to,
/// avoiding reply loops). For example, ":server NOTICE bot :welcome" yields
/// {"server", "bot", "welcome"}.
std::optional<TextMessageView> AsNotice(const MessageView& message);

enum class MembershipChange : std::uint8_t {
    kJoin,
    kPart,
    kKick,
    kNick,
};

/// Normalized view of channel membership and nickname changes. Field meanings depend on `change`:
/// - `kJoin`: `actor` and `nick` are both the joining user; `reason` is empty.
/// - `kPart`: `actor` and `nick` are both the departing user; `reason` is optional.
/// - `kKick`: `actor` removed `nick` from `channel`; `reason` is optional.
/// - `kNick`: global nickname rename from `actor` (old nick) to `nick` (new nick); `channel`
///   and `reason` are empty.
struct MembershipView {
    MembershipChange change;
    std::string_view actor;
    std::string_view channel;
    std::string_view nick;
    std::string_view reason;
};

/// Extract a JOIN, PART, KICK, or NICK event. Examples:
/// - ":alice!u@h JOIN #room" yields {kJoin, "alice", "#room", "alice", ""}.
/// - ":alice!u@h PART #room :bye" yields {kPart, "alice", "#room", "alice", "bye"}.
/// - ":op!u@h KICK #room bot :bye" yields {kKick, "op", "#room", "bot", "bye"}.
/// - ":old!u@h NICK :new" yields {kNick, "old", "", "new", ""}.
std::optional<MembershipView> AsMembershipChange(const MessageView& message);

/// Compare command names using ASCII case folding, e.g. `IsCommand(parsed_ping, "PING")` is true
/// when parsed_ping.command is "pInG". Numeric commands (3-digit server reply codes such as "001"
/// or "433") compare byte for byte.
bool IsCommand(const MessageView& message, std::string_view command);

/// Return how many bytes of chat text will fit when the server forwards a message to its target.
/// For example, a bot sends "hello" to channel #r. The server adds the sender's nickname,
/// username, and host so that recipients can see who spoke. Both lines end in CRLF:
///   Bot sends:       PRIVMSG #r :hello
///   Recipient sees:  :nick!u@h PRIVMSG #r :hello
///
/// An IRC line can contain at most 512 bytes, including the two line-ending bytes (CR and LF).
/// IRCv3 message tags have a separate limit. In `PrivmsgTextBudget("#r", 8)`, the 8 counts only
/// the bytes in `nick!u@h`. The forwarded line uses the following bytes regardless of the text:
/// - 10 for the sender: a colon (1), `nick!u@h` (8), and a space (1).
/// - 8 for the command: `PRIVMSG` (7) and a space (1).
/// - 4 for the destination and text delimiter: `#r` (2), a space (1), and a colon (1).
/// - 2 for the line ending.
///
/// That leaves 512 - 10 - 8 - 4 - 2 = 488 bytes for the text in place of "hello".
/// The function returns 0 if the fixed parts leave no room for text.
std::size_t PrivmsgTextBudget(std::string_view target, std::size_t prefix_bytes);

struct Tag {
    std::string key;
    std::string value;
};

enum class SerializeError : std::uint8_t {
    kInvalidCommand,
    kInvalidParameter,
    kInvalidTag,
    kTooManyParameters,
    kLineTooLong,
};

/// Split valid UTF-8 without copying bytes. For example, ("a猫b", 3) yields {"a", "猫", "b"}.
/// The input must outlive all returned views.
std::expected<std::vector<std::string_view>, SerializeError> SplitText(std::string_view text,
                                                                       std::size_t budget);

/// Validate the raw IRCv3 tag section of an outgoing client message. Client-sent tags are stricter
/// than incoming server tags: IRCv3 limits them to 4094 data bytes (4096 including `@` and the
/// trailing space), requires valid UTF-8 values, and forbids duplicate keys. For example,
/// "a=1;a=2" fails with `SerializeError::kInvalidTag`. All rejections here return `kInvalidTag`.
std::expected<void, SerializeError> ValidateClientTags(const MessageView& message);

/// Serialize an outgoing client message without CRLF (clients omit prefixes; the server adds the
/// sender prefix when forwarding). For example, ("PRIVMSG", {"#r", "hello world"}) yields
/// "PRIVMSG #r :hello world". Set `force_trailing` to keep the leading `:` on the final parameter
/// even for a single word, as conventionally used in "PRIVMSG #r :hello". Rejects invalid fields
/// and bounds tags and body separately per IRCv3.
std::expected<std::string, SerializeError>
SerializeMessage(std::string_view command, std::span<const std::string_view> params,
                 std::span<const Tag> tags = {}, bool force_trailing = false);
} // namespace ircbot

#endif // IRCBOT_MESSAGE_HPP_

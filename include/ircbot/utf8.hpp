#ifndef IRCBOT_UTF8_HPP_
#define IRCBOT_UTF8_HPP_

#include <string_view>

namespace ircbot {
/// Return true if every byte belongs to a complete, valid UTF-8 sequence.
/// For example, ValidUtf8("猫") is true and ValidUtf8("\xe7\x8c") is false.
bool ValidUtf8(std::string_view text);
} // namespace ircbot

#endif // IRCBOT_UTF8_HPP_

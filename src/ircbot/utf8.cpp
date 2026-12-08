#include "ircbot/utf8.hpp"

#include <boost/locale/utf.hpp>

namespace ircbot {
bool ValidUtf8(std::string_view text) {
    auto it = text.begin();
    while (it != text.end()) {
        using namespace boost::locale::utf;
        auto cp = utf_traits<char>::decode(it, text.end());
        if (cp == illegal || cp == incomplete) {
            return false;
        }
    }
    return true;
}
} // namespace ircbot

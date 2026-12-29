#include "mygames.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <set>

namespace mygames {
namespace {

const char kOrderTag[] = "<I class=\"type:x-xmb/module-action\"";

// Reads the text between `open` and `close` inside [from, to); empty when absent.
std::string between(const std::string& s, std::size_t from, std::size_t to, const std::string& open,
                    const std::string& close) {
    const auto b = s.find(open, from);
    if (b == std::string::npos || b >= to) return "";
    const auto start = b + open.size();
    const auto e = s.find(close, start);
    if (e == std::string::npos || e > to) return "";
    return s.substr(start, e - start);
}

std::string decodeEntities(const std::string& s) {
    static const struct {
        const char* from;
        const char* to;
    } kEntities[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}};
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        bool done = false;
        if (s[i] == '&') {
            for (const auto& e : kEntities) {
                const std::string from = e.from;
                if (s.compare(i, from.size(), from) == 0) {
                    out += e.to;
                    i += from.size();
                    done = true;
                    break;
                }
            }
        }
        if (!done) out += s[i++];
    }
    return out;
}

// Value of attribute `name` inside the tag text [b, e).
std::string attr(const std::string& s, std::size_t b, std::size_t e, const std::string& name) {
    const std::string needle = " " + name + "=\"";
    const auto p = s.find(needle, b);
    if (p == std::string::npos || p >= e) return "";
    const auto start = p + needle.size();
    const auto q = s.find('"', start);
    if (q == std::string::npos || q > e) return "";
    return s.substr(start, q - start);
}

std::string platformOf(const std::string& id) {
    // seg_wm_ps3_items -> ps3
    const std::string prefix = "seg_wm_", suffix = "_items";
    if (id.size() <= prefix.size() + suffix.size()) return "";
    if (id.compare(0, prefix.size(), prefix) != 0) return "";
    if (id.compare(id.size() - suffix.size(), suffix.size(), suffix) != 0) return "";
    return id.substr(prefix.size(), id.size() - prefix.size() - suffix.size());
}

// Mount actions are URL encoded.
std::string urlDecode(const std::string& in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size() && std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
            out.push_back(static_cast<char>(std::strtol(in.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

}  // namespace

std::string fileName(const std::string& action) {
    const std::string path = urlDecode(action);
    return path.substr(path.find_last_of('/') + 1);  // npos + 1 == 0: the whole text
}

bool balanced(const std::string& text) {
    std::vector<std::string> stack;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '<') {
            ++i;
            continue;
        }
        const auto close = text.find('>', i);
        if (close == std::string::npos) return false;
        const std::string tag = text.substr(i + 1, close - i - 1);  // between < and >
        i = close + 1;
        if (!tag.empty() && (tag[0] == '?' || tag[0] == '!')) continue;
        if (!tag.empty() && tag[0] == '/') {  // closing tag; "</>" closes a "<>"
            const std::string name = tag.substr(1);
            if (stack.empty() || stack.back() != name) return false;
            stack.pop_back();
            continue;
        }
        if (!tag.empty() && tag.back() == '/') continue;  // self-closing
        const auto sp = tag.find_first_of(" \t");
        stack.push_back(sp == std::string::npos ? tag : tag.substr(0, sp));
    }
    return stack.empty();
}

namespace {

std::string lowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// First "ABCD12345" in the text, empty when none.
std::string findTitleId(const std::string& text) {
    for (std::size_t i = 0; i + 9 <= text.size(); ++i) {
        bool ok = true;
        for (std::size_t k = 0; k < 9 && ok; ++k) {
            const unsigned char c = static_cast<unsigned char>(text[i + k]);
            ok = k < 4 ? (c >= 'A' && c <= 'Z') : std::isdigit(c) != 0;
        }
        if (ok && (i == 0 || !std::isalnum(static_cast<unsigned char>(text[i - 1]))) &&
            (i + 9 == text.size() || !std::isalnum(static_cast<unsigned char>(text[i + 9]))))
            return text.substr(i, 9);
    }
    return "";
}

}  // namespace

bool retailId(const std::string& id) {
    if (id.size() != 9 || findTitleId(id) != id) return false;
    return id.compare(0, 2, "BL") == 0 || id.compare(0, 2, "BC") == 0 || id.compare(0, 2, "NP") == 0;
}

Category categoryOf(const Game& game, const std::function<std::string(const std::string&)>& idOf) {
    Category cat;
    std::string path = urlDecode(game.action);
    const auto dev = path.find("/dev_");
    if (dev == std::string::npos) return cat;
    path = path.substr(dev);
    const std::string low = lowerAscii(path);

    const auto roms = low.find("/roms/");
    if (roms != std::string::npos) {
        cat.kind = Kind::Rom;
        const auto from = roms + 6, to = path.find('/', from);
        cat.system = path.substr(from, to == std::string::npos ? std::string::npos : to - from);
        for (char& c : cat.system) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return cat;
    }
    // a game folder, not an image: .../GAMES/<folder>
    static const char* kFolders[] = {"/games/", "/gamez/", "/game/"};
    bool folder = false;
    for (const char* f : kFolders) folder = folder || low.find(f) != std::string::npos;
    if (!folder || low.find(".iso") != std::string::npos) return cat;
    std::string id = findTitleId(game.info);
    if (id.empty() && idOf) id = idOf(path);
    if (!id.empty() && !retailId(id)) cat.kind = Kind::Homebrew;
    return cat;
}

std::string platformLabel(const std::string& platform) {
    if (platform == "ps3") return "PS3";
    if (platform == "ps2") return "PS2";
    if (platform == "psx") return "PS1";
    if (platform == "psp") return "PSP";
    std::string up = platform;
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return up;
}

std::optional<List> List::parse(const std::string& text) {
    if (!balanced(text)) return std::nullopt;

    List list;
    list.text_ = text;

    // Segment boundaries: every `<V id="...">` up to the next one (or the end).
    struct Span {
        std::string id;
        std::size_t begin, end;
    };
    std::vector<Span> spans;
    const std::string vOpen = "<V id=\"";
    for (auto p = text.find(vOpen); p != std::string::npos; p = text.find(vOpen, p + 1)) {
        const auto idStart = p + vOpen.size();
        const auto idEnd = text.find('"', idStart);
        if (idEnd == std::string::npos) return std::nullopt;
        spans.push_back({text.substr(idStart, idEnd - idStart), p, text.size()});
    }
    for (std::size_t i = 0; i + 1 < spans.size(); ++i) spans[i].end = spans[i + 1].begin;

    for (const Span& sp : spans) {
        const std::string platform = platformOf(sp.id);
        if (platform.empty()) continue;

        // Definitions: <T key="K" include="inc"> ... </T>
        std::map<std::string, Game> defs;
        const std::string tOpen = "<T key=\"";
        for (auto p = text.find(tOpen, sp.begin); p != std::string::npos && p < sp.end; p = text.find(tOpen, p + 1)) {
            const auto tagEnd = text.find('>', p);
            const auto bodyEnd = text.find("</T>", p);
            if (tagEnd == std::string::npos || bodyEnd == std::string::npos || bodyEnd > sp.end) return std::nullopt;
            const std::string key = attr(text, p, tagEnd, "key");
            if (key.empty() || key == "inc") continue;
            Game g;
            g.key = key;
            g.title = decodeEntities(between(text, tagEnd, bodyEnd, "<P key=\"title\"><>", "</>"));
            g.icon = decodeEntities(between(text, tagEnd, bodyEnd, "<P key=\"icon\"><>", "</>"));
            g.action = decodeEntities(between(text, tagEnd, bodyEnd, "<P key=\"module_action\"><>", "</>"));
            g.info = decodeEntities(between(text, tagEnd, bodyEnd, "<P key=\"info\"><>", "</>"));
            defs[key] = g;
        }

        // Display order: <I class="type:x-xmb/module-action" key="K" attr="K"/>
        std::vector<Slot> slots;
        Segment seg;
        seg.id = sp.id;
        seg.platform = platform;
        std::set<std::string> seen;
        for (auto p = text.find(kOrderTag, sp.begin); p != std::string::npos && p < sp.end;
             p = text.find(kOrderTag, p + 1)) {
            const auto close = text.find("/>", p);
            if (close == std::string::npos || close > sp.end) return std::nullopt;
            Slot slot;
            slot.begin = p;
            slot.end = close + 2;
            slot.key = attr(text, p, close, "key");
            const auto it = defs.find(slot.key);
            if (it == defs.end() || !seen.insert(slot.key).second) return std::nullopt;  // unknown or repeated key
            seg.games.push_back(it->second);
            slots.push_back(slot);
        }
        if (seg.games.empty()) continue;
        list.segments_.push_back(std::move(seg));
        list.slots_.push_back(std::move(slots));
    }
    if (list.segments_.empty()) return std::nullopt;
    return list;
}

std::optional<std::string> List::reordered(std::size_t index, const std::vector<std::string>& order) const {
    std::vector<std::vector<std::string>> orders(segments_.size());
    if (index >= segments_.size()) return std::nullopt;
    orders[index] = order;
    return reorderedAll(orders);
}

std::optional<std::string> List::reorderedAll(const std::vector<std::vector<std::string>>& orders) const {
    if (orders.size() != segments_.size()) return std::nullopt;

    // New text of each slot, in slot order of the whole file.
    std::vector<std::pair<std::size_t, std::pair<std::size_t, std::string>>> edits;  // begin -> (end, text)
    for (std::size_t s = 0; s < segments_.size(); ++s) {
        const std::vector<std::string>& order = orders[s];
        if (order.empty()) continue;
        const auto& slots = slots_[s];
        if (order.size() != slots.size()) return std::nullopt;

        std::map<std::string, std::string> tagOf;
        for (const Slot& slot : slots) tagOf[slot.key] = text_.substr(slot.begin, slot.end - slot.begin);
        std::set<std::string> used;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            const auto it = tagOf.find(order[i]);
            if (it == tagOf.end() || !used.insert(order[i]).second) return std::nullopt;
            edits.push_back({slots[i].begin, {slots[i].end, it->second}});
        }
    }
    std::sort(edits.begin(), edits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    std::string out;
    out.reserve(text_.size());
    std::size_t cursor = 0;
    for (const auto& e : edits) {
        out.append(text_, cursor, e.first - cursor);
        out += e.second.second;
        cursor = e.second.first;
    }
    out.append(text_, cursor, std::string::npos);
    if (!balanced(out)) return std::nullopt;
    return out;
}

std::string relinkIcons(const std::string& text, const std::function<std::string(const std::string&)>& coverOf, int* changed) {
    static const std::string kAction = "<P key=\"module_action\"><>", kIcon = "<P key=\"icon\"><>", kEnd = "</>";
    std::string out;
    int count = 0;
    std::size_t pos = 0;
    while (true) {
        const auto t = text.find("<T key=\"", pos);
        if (t == std::string::npos) break;
        const auto close = text.find("</T>", t);
        if (close == std::string::npos) break;
        out.append(text, pos, t - pos);
        std::string block = text.substr(t, close - t);
        const auto act = block.find(kAction);
        const auto ic = block.find(kIcon);
        if (act != std::string::npos && ic != std::string::npos) {
            const auto aStart = act + kAction.size(), aEnd = block.find(kEnd, aStart);
            const auto iStart = ic + kIcon.size(), iEnd = block.find(kEnd, iStart);
            const std::string icon = iEnd == std::string::npos ? "" : block.substr(iStart, iEnd - iStart);
            // webMAN's placeholder, or the ICON0 it extracted into wmtmp (the disc's logo) while the game had no cover
            const bool standIn = icon.find("/wm_icons/") != std::string::npos || icon.compare(0, 20, "/dev_hdd0/tmp/wmtmp/") == 0;
            if (aEnd != std::string::npos && iEnd != std::string::npos && standIn) {
                std::string base = urlDecode(block.substr(aStart, aEnd - aStart));
                const auto dev = base.find("/dev_");
                if (dev != std::string::npos) {
                    base = base.substr(dev);
                    const auto dot = base.rfind('.');
                    if (dot != std::string::npos && dot > base.rfind('/')) base.resize(dot);
                    const std::string cover = coverOf(base);
                    if (!cover.empty() && cover != icon) {  // an NTFS game's own cover in wmtmp is already linked
                        block.replace(iStart, iEnd - iStart, cover);
                        ++count;
                    }
                }
            }
        }
        out += block;
        pos = close;
    }
    out.append(text, pos, std::string::npos);
    if (changed) *changed = count;
    return out;
}

}  // namespace mygames

// The lines drawn in a PDF file (FR-IMP-04). Objects are found by going through the file from the
// start, not by its cross-reference table: a later version of an object replaces an earlier one, as
// in an updated file, and a file with a damaged table reads as well as a whole one (NFR-QUAL-05).
#include "import_shared.hpp"
#include "text_encoding.hpp"

#include <fuail/core/pdf_import.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <miniz.h>
#include <set>
#include <utility>

namespace fuail::io::pdf {

namespace {

using pattern::Cubic;
using pattern::Vec2;

// Budgets for one file.
constexpr std::size_t max_objects = 1'000'000;
constexpr std::size_t max_decoded =
    std::size_t{256} * 1024 * 1024;           // bytes into and out of all filters
constexpr std::size_t max_values = 4'000'000; // in all its objects: small ones fill much memory
constexpr std::size_t max_operands = 100'000; // of one drawing operator, arrays' included
constexpr std::size_t max_segments = 400'000;
constexpr std::size_t max_operators = 20'000'000;
constexpr std::size_t max_pages = 2000;
constexpr std::size_t max_kinds = 2000;
constexpr int max_depth = 32; // of nested values, forms and page tree nodes

struct Value {
    enum class Type : std::uint8_t { null, boolean, number, string, name, word, array, dict, ref };
    Type type = Type::null;
    double number = 0.0; // of a ref: the object's number; of a boolean: 0 or 1
    std::string text{};  // of a string, name or word (an operator)
    std::vector<Value> items{};
    std::map<std::string, Value> entries{};

    [[nodiscard]] bool is(Type t) const { return type == t; }
    [[nodiscard]] bool named(std::string_view name) const {
        return type == Type::name && text == name;
    }
    // A dictionary's entry; null when there is none.
    [[nodiscard]] const Value& operator[](const std::string& key) const {
        static const Value none;
        const auto it = entries.find(key);
        return it == entries.end() ? none : it->second;
    }
};
using Type = Value::Type;

struct Object {
    Value value;
    std::string_view stream{}; // as stored
    std::size_t at = 0;        // where in the file it, or the stream it is packed in, stands
    bool has_stream = false;
};

bool is_space(char c) {
    return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0';
}

bool is_delimiter(char c) {
    return std::string_view("()<>[]{}/%").find(c) != std::string_view::npos;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Values from a file's body or a content stream.
class Lexer {
public:
    // Reads no more than `room` values, which it counts down.
    Lexer(std::string_view text, std::size_t& room, std::size_t at = 0)
        : text_(text), at_(at), room_(room) {}

    [[nodiscard]] std::size_t at() const { return at_; }
    void seek(std::size_t at) { at_ = std::min(at, text_.size()); }

    void skip_space() {
        while (at_ < text_.size()) {
            if (is_space(text_[at_])) {
                ++at_;
            } else if (text_[at_] == '%') {
                while (at_ < text_.size() && text_[at_] != '\n' && text_[at_] != '\r') {
                    ++at_;
                }
            } else {
                return;
            }
        }
    }

    // Nullopt at the end of the text, of the array or dictionary around it, or of the room.
    // `refs`: read "12 0 R" as one value, which a content stream does not have.
    std::optional<Value> next(bool refs, int depth = 0) {
        skip_space();
        if (at_ >= text_.size() || room_ == 0) {
            return std::nullopt;
        }
        --room_;
        const char c = text_[at_];
        if (c == '/') {
            ++at_;
            return Value{.type = Type::name, .text = name()};
        }
        if (c == '(') {
            return Value{.type = Type::string, .text = literal()};
        }
        if (c == '<' && at_ + 1 < text_.size() && text_[at_ + 1] == '<') {
            at_ += 2;
            return dictionary(refs, depth);
        }
        if (c == '<') {
            return Value{.type = Type::string, .text = hexadecimal()};
        }
        if (c == '[') {
            ++at_;
            Value out{.type = Type::array};
            while (depth < max_depth) {
                std::optional<Value> item = next(refs, depth + 1);
                if (!item) {
                    break;
                }
                out.items.push_back(*std::move(item));
            }
            skip_space();
            if (at_ < text_.size() && text_[at_] == ']') {
                ++at_;
            }
            return out;
        }
        if (c == ']' || (c == '>' && depth > 0)) {
            return std::nullopt;
        }
        if (is_delimiter(c)) { // stray
            ++at_;
            return Value{};
        }
        const std::string_view word = token();
        if (const std::optional<double> number = as_number(word)) {
            if (refs) {
                const std::size_t back = at_;
                skip_space();
                const std::string_view generation = token();
                skip_space();
                if (!generation.empty() && std::ranges::all_of(generation, is_digit) &&
                    token() == "R" && *number >= 0.0 && *number < 1e15) {
                    return Value{.type = Type::ref, .number = *number};
                }
                at_ = back;
            }
            return Value{.type = Type::number, .number = *number};
        }
        if (word == "true" || word == "false") {
            return Value{.type = Type::boolean, .number = word == "true" ? 1.0 : 0.0};
        }
        if (word == "null") {
            return Value{};
        }
        return Value{.type = Type::word, .text = std::string(word)};
    }

    static bool is_digit(char c) { return c >= '0' && c <= '9'; }

private:
    std::string_view token() {
        const std::size_t start = at_;
        while (at_ < text_.size() && !is_space(text_[at_]) && !is_delimiter(text_[at_])) {
            ++at_;
        }
        return text_.substr(start, at_ - start);
    }

    static std::optional<double> as_number(std::string_view word) {
        if (word.starts_with('+')) {
            word.remove_prefix(1);
        }
        double out = 0.0;
        const auto [end, code] =
            std::from_chars(word.data(), word.data() + word.size(), out, std::chars_format::fixed);
        const bool good = !word.empty() && code == std::errc{} && end == word.data() + word.size();
        return good && std::isfinite(out) ? std::optional(out) : std::nullopt;
    }

    std::string name() {
        std::string out;
        const std::string_view raw = token();
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '#' && i + 2 < raw.size() && hex_digit(raw[i + 1]) >= 0 &&
                hex_digit(raw[i + 2]) >= 0) {
                out += static_cast<char>(hex_digit(raw[i + 1]) * 16 + hex_digit(raw[i + 2]));
                i += 2;
            } else {
                out += raw[i];
            }
        }
        return out;
    }

    std::string literal() {
        std::string out;
        int open = 0;
        while (at_ < text_.size()) {
            const char c = text_[at_++];
            if (c == '(' && open++ == 0) {
                continue;
            }
            if (c == ')' && --open == 0) {
                break;
            }
            if (c != '\\' || at_ >= text_.size()) {
                out += c;
                continue;
            }
            const char escaped = text_[at_++];
            if (escaped >= '0' && escaped <= '7') {
                int code = escaped - '0';
                for (int i = 0;
                     i < 2 && at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '7'; ++i) {
                    code = code * 8 + (text_[at_++] - '0');
                }
                out += static_cast<char>(code % 256);
            } else if (escaped == '\r' || escaped == '\n') { // the string goes on
                if (escaped == '\r' && at_ < text_.size() && text_[at_] == '\n') {
                    ++at_;
                }
            } else {
                const std::string_view from = "nrtbf";
                const std::size_t i = from.find(escaped);
                out += i == std::string_view::npos ? escaped : "\n\r\t\b\f"[i];
            }
        }
        return out;
    }

    std::string hexadecimal() {
        std::string out;
        int high = -1;
        for (++at_; at_ < text_.size() && text_[at_] != '>'; ++at_) {
            const int digit = hex_digit(text_[at_]);
            if (digit < 0) {
                continue;
            }
            if (high < 0) {
                high = digit;
            } else {
                out += static_cast<char>(high * 16 + digit);
                high = -1;
            }
        }
        at_ = std::min(at_ + 1, text_.size());
        if (high >= 0) {
            out += static_cast<char>(high * 16);
        }
        return out;
    }

    Value dictionary(bool refs, int depth) {
        Value out{.type = Type::dict};
        while (depth < max_depth) {
            const std::optional<Value> key = next(refs, depth + 1);
            if (!key) {
                break;
            }
            if (!key->is(Type::name)) {
                continue;
            }
            std::optional<Value> value = next(refs, depth + 1);
            if (!value) {
                break;
            }
            out.entries.insert_or_assign(key->text, *std::move(value));
        }
        skip_space();
        for (int i = 0; i < 2 && at_ < text_.size() && text_[at_] == '>'; ++i) {
            ++at_;
        }
        return out;
    }

    std::string_view text_;
    std::size_t at_ = 0;
    std::size_t& room_;
};

// ---- Stream filters ---------------------------------------------------------------------------

// What a damaged stream gave before the damage is kept.
std::string inflate(std::string_view in, std::size_t room) {
    std::string out;
    mz_stream stream{};
    if (mz_inflateInit(&stream) != MZ_OK) {
        return out;
    }
    stream.next_in = reinterpret_cast<const unsigned char*>(in.data());
    stream.avail_in = static_cast<unsigned int>(std::min<std::size_t>(in.size(), UINT32_MAX));
    std::vector<unsigned char> chunk(std::size_t{64} * 1024);
    int status = MZ_OK;
    while (status == MZ_OK && out.size() < room) {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<unsigned int>(chunk.size());
        status = mz_inflate(&stream, MZ_SYNC_FLUSH);
        const std::size_t made = chunk.size() - stream.avail_out;
        out.append(reinterpret_cast<const char*>(chunk.data()), made);
        if (made == 0 && stream.avail_in == 0) {
            break;
        }
    }
    mz_inflateEnd(&stream);
    return out;
}

std::string ascii85(std::string_view in) {
    std::string out;
    std::uint32_t group = 0;
    int count = 0;
    const auto flush = [&](int bytes) {
        for (int i = 0; i < bytes; ++i, group <<= 8U) {
            out += static_cast<char>(group >> 24U);
        }
        group = 0;
        count = 0;
    };
    for (const char c : in) {
        if (c == '~') {
            break;
        }
        if (c == 'z' && count == 0) {
            out.append(4, '\0');
        } else if (c >= '!' && c <= 'u') {
            group = group * 85 + static_cast<std::uint32_t>(c - '!');
            if (++count == 5) {
                flush(4);
            }
        }
    }
    if (count > 1) {
        const int bytes = count - 1;
        for (; count < 5; ++count) {
            group = group * 85 + 84;
        }
        flush(bytes);
    }
    return out;
}

std::string ascii_hex(std::string_view in) {
    std::string wrapped = "<";
    wrapped += in.substr(0, in.find('>'));
    wrapped += '>';
    std::size_t room = 1;
    const std::optional<Value> value = Lexer(wrapped, room).next(false);
    return value ? value->text : std::string();
}

// The PNG predictors, which cross-reference and object streams use (and TIFF's, which only
// pictures do, is not read).
std::string unpredict(const std::string& in, std::size_t columns, std::size_t pixel) {
    std::string out;
    std::string above(columns, '\0');
    for (std::size_t at = 0; at + 1 < in.size(); at += columns + 1) {
        const char filter = in[at];
        std::string row = in.substr(at + 1, columns);
        row.resize(columns, '\0');
        for (std::size_t i = 0; i < columns; ++i) {
            const int left = i >= pixel ? static_cast<unsigned char>(row[i - pixel]) : 0;
            const int up = static_cast<unsigned char>(above[i]);
            const int corner = i >= pixel ? static_cast<unsigned char>(above[i - pixel]) : 0;
            int add = 0;
            if (filter == 1) {
                add = left;
            } else if (filter == 2) {
                add = up;
            } else if (filter == 3) {
                add = (left + up) / 2;
            } else if (filter == 4) {
                const int p = left + up - corner;
                const int a = std::abs(p - left);
                const int b = std::abs(p - up);
                const int c = std::abs(p - corner);
                add = a <= b && a <= c ? left : b <= c ? up : corner;
            }
            row[i] = static_cast<char>(static_cast<unsigned char>(row[i]) + add);
        }
        out += row;
        above = std::move(row);
    }
    return out;
}

// ---- The file's objects -----------------------------------------------------------------------

class File {
public:
    explicit File(std::string_view bytes) : bytes_(bytes) {
        find_objects();
        unpack_object_streams();
    }

    [[nodiscard]] bool locked() const { return locked_; }
    [[nodiscard]] bool too_large() const { return too_large_; }

    // What `v` stands for, through references: `v` itself when it is not one, so it must outlast
    // the use.
    [[nodiscard]] const Value& get(const Value& v) const {
        const Object* o = object(v);
        return o != nullptr ? o->value : v; // NOLINT(bugprone-return-const-ref-from-parameter)
    }

    // The object that a chain of references leads to; null if `v` is not a reference to one.
    [[nodiscard]] const Object* object(const Value& v) const {
        static const Object none;
        const Value* at = &v;
        for (int i = 0; i < max_depth && at->is(Type::ref); ++i) {
            const auto it = objects_.find(static_cast<std::int64_t>(at->number));
            if (it == objects_.end()) {
                return &none;
            }
            if (!it->second.value.is(Type::ref)) {
                return &it->second;
            }
            at = &it->second.value;
        }
        return at->is(Type::ref) ? &none : nullptr;
    }

    // A stream's bytes; nullopt if they are packed in a way that is not read.
    [[nodiscard]] std::optional<std::string> decoded(const Object& o) {
        const Value& dict = o.value;
        std::vector<Value> filters = listed(get(either(dict, "Filter", "F")));
        const std::vector<Value> params = listed(get(either(dict, "DecodeParms", "DP")));
        // Every stage of every use counts: a stream may be named any number of times.
        const auto spend = [this](std::size_t size) {
            spent_ += size;
            too_large_ = too_large_ || spent_ >= max_decoded;
        };
        spend(o.stream.size());
        if (too_large_) {
            return std::string();
        }
        std::string out(o.stream);
        for (std::size_t i = 0; i < filters.size(); ++i) {
            const std::string& filter = get(filters[i]).text;
            if (filter == "FlateDecode" || filter == "Fl") {
                out = inflate(out, max_decoded - std::min(max_decoded, spent_));
                const Value& p = i < params.size() ? get(params[i]) : Value{};
                if (number(p["Predictor"], 1.0) >= 10.0) {
                    const double bits = std::clamp(number(p["BitsPerComponent"], 8.0), 1.0, 16.0) *
                                        std::clamp(number(p["Colors"], 1.0), 1.0, 32.0);
                    const double columns = std::clamp(number(p["Columns"], 1.0), 1.0, 1e5);
                    out = unpredict(out, static_cast<std::size_t>((columns * bits + 7.0) / 8.0),
                                    static_cast<std::size_t>(std::max(1.0, bits / 8.0)));
                }
            } else if (filter == "ASCII85Decode" || filter == "A85") {
                out = ascii85(out);
            } else if (filter == "ASCIIHexDecode" || filter == "AHx") {
                out = ascii_hex(out);
            } else {
                return std::nullopt;
            }
            spend(out.size());
            if (too_large_) {
                return std::string();
            }
        }
        return out;
    }

    // The document's catalogue: what the last trailer names, or the last one there is.
    [[nodiscard]] const Value& catalogue() const {
        static const Value none;
        if (get(root_)["Pages"].is(Type::ref)) {
            return get(root_);
        }
        const Value* found = &none;
        for (const auto& [number, o] : objects_) {
            if (o.value["Type"].named("Catalog")) {
                found = &o.value;
            }
        }
        return *found;
    }

    [[nodiscard]] double number(const Value& v, double otherwise) const {
        const Value& n = get(v);
        return n.is(Type::number) ? n.number : otherwise;
    }

    [[nodiscard]] static std::vector<Value> listed(const Value& v) {
        return v.is(Type::array)  ? v.items
               : v.is(Type::null) ? std::vector<Value>{}
                                  : std::vector<Value>{v};
    }

private:
    static const Value& either(const Value& dict, const char* name, const char* brief) {
        const Value& v = dict[name];
        return v.is(Type::null) ? dict[brief] : v;
    }

    void trailer(const Value& dict) {
        if (!dict["Encrypt"].is(Type::null)) {
            locked_ = true;
        }
        if (!dict["Root"].is(Type::null)) {
            root_ = dict["Root"];
        }
    }

    // Every "12 0 obj" in the file, and every trailer.
    void find_objects() {
        std::size_t at = 0;
        std::size_t end = 0; // of the file, or of what an update added to it
        while (at < bytes_.size()) {
            const std::size_t obj = bytes_.find("obj", at);
            if (end != std::string_view::npos && end <= at) {
                end = bytes_.find("trailer", at);
            }
            if (end < obj) {
                // Its text ends at the next object or trailer, if not before.
                const std::size_t after = std::min(obj, bytes_.find("trailer", end + 7));
                Lexer in(bytes_.substr(0, after), room_, end + 7);
                if (const std::optional<Value> dict = in.next(true)) {
                    trailer(*dict);
                }
                at = end + 7;
                continue;
            }
            if (obj == std::string_view::npos) {
                return;
            }
            at = obj + 3;
            const std::optional<std::int64_t> number = numbered(obj);
            if (!number) {
                continue;
            }
            if (objects_.size() >= max_objects) {
                too_large_ = true;
                return;
            }
            at = read_object(*number, obj + 3);
            if (room_ == 0) {
                too_large_ = true;
                return;
            }
        }
    }

    // The object number in "12 0 " before `obj`.
    [[nodiscard]] std::optional<std::int64_t> numbered(std::size_t obj) const {
        std::size_t i = obj;
        const auto spaces = [&] {
            const std::size_t from = i;
            while (i > 0 && is_space(bytes_[i - 1])) {
                --i;
            }
            return i < from;
        };
        const auto digits = [&]() -> std::optional<std::int64_t> {
            const std::size_t to = i;
            while (i > 0 && Lexer::is_digit(bytes_[i - 1])) {
                --i;
            }
            std::int64_t out = 0;
            const auto [end, code] = std::from_chars(bytes_.data() + i, bytes_.data() + to, out);
            return i < to && code == std::errc{} ? std::optional(out) : std::nullopt;
        };
        spaces();
        if (!digits() || !spaces()) {
            return std::nullopt;
        }
        return digits();
    }

    // Returns where the search goes on.
    std::size_t read_object(std::int64_t number, std::size_t from) {
        Lexer in(bytes_, room_, from);
        std::optional<Value> value = in.next(true);
        if (!value) {
            return from;
        }
        Object o{.value = *std::move(value), .at = from};
        in.skip_space();
        std::size_t end = in.at();
        if (o.value.is(Type::dict) && bytes_.substr(end).starts_with("stream")) {
            end += 6;
            if (bytes_.substr(end).starts_with("\r\n")) {
                end += 2;
            } else if (end < bytes_.size() && (bytes_[end] == '\n' || bytes_[end] == '\r')) {
                ++end;
            }
            const std::size_t start = end;
            const double length = this->number(o.value["Length"], -1.0);
            const auto ends_at = [&](std::size_t at) {
                const std::string_view after = bytes_.substr(at, 20); // a line end or two, no more
                const std::size_t word = after.find("endstream");
                return word != std::string_view::npos &&
                       std::ranges::all_of(after.substr(0, word), is_space);
            };
            if (length >= 0.0 && length <= static_cast<double>(bytes_.size() - start) &&
                ends_at(start + static_cast<std::size_t>(length))) {
                end = start + static_cast<std::size_t>(length);
            } else {
                end = std::min(bytes_.find("endstream", start), bytes_.size());
            }
            o.stream = bytes_.substr(start, end - start);
            o.has_stream = true;
            if (o.value["Type"].named("XRef")) {
                trailer(o.value);
            }
            if (o.value["Type"].named("ObjStm")) {
                packed_.push_back(number);
            }
        }
        objects_.insert_or_assign(number, std::move(o));
        return end;
    }

    // Objects kept inside compressed streams (PDF 1.5). What stands later in the file is newer.
    void unpack_object_streams() {
        std::map<std::int64_t, Object> inner;
        for (const std::int64_t number : packed_) {
            const auto it = objects_.find(number);
            if (it == objects_.end() || !it->second.has_stream) {
                continue;
            }
            const std::optional<std::string> body = decoded(it->second);
            if (!body) {
                continue;
            }
            const double first = this->number(it->second.value["First"], 0.0);
            Lexer index(*body, room_);
            std::size_t unread = body->size(); // objects do not share their text
            const double count = this->number(it->second.value["N"], 0.0);
            for (std::size_t i = 0; static_cast<double>(i) < count; ++i) {
                const std::optional<Value> id = index.next(false);
                const std::optional<Value> offset = index.next(false);
                if (!id || !offset || !id->is(Type::number) || !offset->is(Type::number)) {
                    break;
                }
                const double at = first + offset->number;
                if (inner.size() >= max_objects || room_ == 0) {
                    too_large_ = true;
                    return;
                }
                if (at >= 0.0 && at < static_cast<double>(body->size()) && id->number >= 0.0 &&
                    id->number < 1e15) {
                    Lexer in(*body, room_, static_cast<std::size_t>(at));
                    std::optional<Value> v = in.next(true);
                    const std::size_t read = in.at() - static_cast<std::size_t>(at);
                    if (read > unread) {
                        too_large_ = true;
                        return;
                    }
                    unread -= read;
                    if (v) {
                        inner.insert_or_assign(static_cast<std::int64_t>(id->number),
                                               Object{.value = *std::move(v), .at = it->second.at});
                    }
                }
            }
        }
        for (auto& [number, o] : inner) {
            Object& kept = objects_[number];
            if (kept.at <= o.at) {
                kept = std::move(o);
            }
        }
    }

    std::string_view bytes_;
    std::map<std::int64_t, Object> objects_;
    std::vector<std::int64_t> packed_;
    Value root_;
    std::size_t spent_ = 0;
    std::size_t room_ = max_values;
    bool locked_ = false;
    bool too_large_ = false;
};

// ---- Content streams --------------------------------------------------------------------------

// x' = a x + c y + e, y' = b x + d y + f.
struct Matrix {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    [[nodiscard]] Vec2 operator()(Vec2 p) const {
        return {a * p.x + c * p.y + e, b * p.x + d * p.y + f};
    }
};

// `m` after `n`.
Matrix operator*(const Matrix& m, const Matrix& n) {
    return {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,       m.a * n.c + m.c * n.d,
            m.b * n.c + m.d * n.d, m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

// Text strings are UTF-16 with a mark, UTF-8 with a mark, or close to Windows-1252.
std::string text_of(const std::string& raw) {
    if (raw.starts_with("\xFE\xFF")) {
        std::string escaped;
        const char* digits = "0123456789ABCDEF";
        for (std::size_t i = 2; i + 1 < raw.size(); i += 2) {
            escaped += "\\U+";
            for (const char c : {raw[i], raw[i + 1]}) {
                const unsigned int byte = static_cast<unsigned char>(c);
                escaped += digits[byte / 16];
                escaped += digits[byte % 16];
            }
        }
        return decode_dxf_escapes(escaped);
    }
    if (raw.starts_with("\xEF\xBB\xBF")) {
        return from_windows_1252(to_windows_1252(std::string_view(raw).substr(3), '?'));
    }
    return from_windows_1252(raw);
}

class Interpreter {
public:
    Interpreter(File& file, Drawing& out, std::set<std::int64_t> hidden)
        : file_(file), out_(out), hidden_(std::move(hidden)) {}

    [[nodiscard]] bool too_large() const { return too_large_; }

    void page(const Value& resources, const Value& contents, const Matrix& to_mm) {
        state_ = {};
        state_.ctm = to_mm;
        std::string all;
        const Value& parts = file_.get(contents);
        for (const Value& part : parts.is(Type::array) ? parts.items : std::vector{contents}) {
            if (const std::optional<std::string> text = stream(part)) {
                all += *text;
                all += '\n';
            }
        }
        run(all, resources, 0);
    }

private:
    struct State {
        Matrix ctm;
        std::array<double, 3> stroke{};
        std::array<double, 3> fill{};
        double width = 1.0;
        std::vector<double> dash;
        std::string layer;
        bool shown = true;
    };

    std::optional<std::string> stream(const Value& ref) {
        const Object* o = file_.object(ref);
        if (o == nullptr || !o->has_stream) {
            return std::nullopt;
        }
        std::optional<std::string> text = file_.decoded(*o);
        too_large_ = too_large_ || file_.too_large();
        if (!text && !warned_) {
            warned_ = true;
            out_.warnings.push_back({"pdf_import.warning.packed", {}});
        }
        return text;
    }

    void run(std::string_view text, const Value& resources, int depth) {
        std::size_t room = max_operands;
        Lexer in(text, room);
        std::vector<Value> args;
        std::vector<State> saved;
        std::vector<std::pair<std::string, bool>> marked; // the layers around BDC ... EMC
        subpaths_.clear();
        while (!too_large_) {
            std::optional<Value> v = in.next(false);
            if (!v) {
                in.skip_space();
                if (in.at() >= text.size()) {
                    return;
                }
                in.seek(in.at() + 1); // a stray bracket
                room = max_operands;
                continue;
            }
            if (!v->is(Type::word)) {
                args.push_back(*std::move(v));
                if (args.size() > 1000 || room == 0) {
                    args.clear();
                    room = max_operands;
                }
                continue;
            }
            room = max_operands;
            if (++operators_ > max_operators) {
                too_large_ = true;
                return;
            }
            const std::string& op = v->text;
            if (op == "q") {
                if (saved.size() < 1000) {
                    saved.push_back(state_);
                }
            } else if (op == "Q") {
                if (!saved.empty()) {
                    state_ = std::move(saved.back());
                    saved.pop_back();
                }
            } else if (op == "BI") {
                skip_picture(in, text);
            } else if (op == "BDC" || op == "BMC") {
                if (marked.size() >= 1000) {
                    too_large_ = true;
                    return;
                }
                marked.emplace_back(state_.layer, state_.shown);
                if (op == "BDC" && args.size() == 2 && args[0].named("OC") &&
                    args[1].is(Type::name)) {
                    layer(file_.get(resources["Properties"])[args[1].text]);
                }
            } else if (op == "EMC") {
                if (!marked.empty()) {
                    std::tie(state_.layer, state_.shown) = marked.back();
                    marked.pop_back();
                }
            } else if (op == "Do") {
                if (args.size() == 1 && depth < max_depth) {
                    form(file_.get(resources["XObject"])[args[0].text], resources, depth);
                }
            } else if (op == "gs") {
                if (args.size() == 1) {
                    const Value& g = file_.get(file_.get(resources["ExtGState"])[args[0].text]);
                    state_.width = file_.number(g["LW"], state_.width);
                    const Value& d = file_.get(g["D"]);
                    if (d.items.size() == 2) {
                        dash(file_.get(d.items[0]));
                    }
                }
            } else {
                simple(op, args);
            }
            args.clear();
        }
    }

    // Operators that need nothing but their numbers.
    void simple(const std::string& op, const std::vector<Value>& args) {
        std::vector<double> n;
        for (const Value& a : args) {
            if (a.is(Type::number)) {
                n.push_back(a.number);
            }
        }
        const auto has = [&](std::size_t count) { return n.size() == count; };
        if (op == "cm" && has(6)) {
            state_.ctm = state_.ctm * Matrix{n[0], n[1], n[2], n[3], n[4], n[5]};
        } else if (op == "w" && has(1)) {
            state_.width = n[0];
        } else if (op == "d" && !args.empty()) {
            dash(args[0]);
        } else if (op == "G" || op == "RG" || op == "K" || op == "SC" || op == "SCN") {
            colour(state_.stroke, n);
        } else if (op == "g" || op == "rg" || op == "k" || op == "sc" || op == "scn") {
            colour(state_.fill, n);
        } else if (op == "CS") {
            state_.stroke = {};
        } else if (op == "cs") {
            state_.fill = {};
        } else if (op == "m" && has(2)) {
            subpaths_.push_back({});
            start_ = at_ = {n[0], n[1]};
        } else if (op == "l" && has(2)) {
            segment(at_, {n[0], n[1]}, {n[0], n[1]});
        } else if (op == "c" && has(6)) {
            segment({n[0], n[1]}, {n[2], n[3]}, {n[4], n[5]});
        } else if (op == "v" && has(4)) {
            segment(at_, {n[0], n[1]}, {n[2], n[3]});
        } else if (op == "y" && has(4)) {
            segment({n[0], n[1]}, {n[2], n[3]}, {n[2], n[3]});
        } else if (op == "h") {
            close();
        } else if (op == "re" && has(4)) {
            const Vec2 low{n[0], n[1]};
            subpaths_.push_back({});
            start_ = at_ = low;
            for (const Vec2 to :
                 {low + Vec2{n[2], 0.0}, low + Vec2{n[2], n[3]}, low + Vec2{0.0, n[3]}}) {
                segment(at_, to, to);
            }
            close();
        } else if (op == "S" || op == "B" || op == "B*") {
            paint(true);
        } else if (op == "s" || op == "b" || op == "b*") {
            close();
            paint(true);
        } else if (op == "f" || op == "F" || op == "f*") {
            paint(false);
        } else if (op == "n") {
            subpaths_.clear();
        }
    }

    void segment(Vec2 c1, Vec2 c2, Vec2 to) {
        if (subpaths_.empty()) {
            return; // no current point
        }
        if (subpaths_.back().closed) { // goes on from where the closed one began
            subpaths_.push_back({});
            start_ = at_;
        }
        if (++segments_ > max_segments) {
            too_large_ = true;
            return;
        }
        const Matrix& m = state_.ctm;
        const Cubic s{m(at_), m(c1), m(c2), m(to)};
        for (const Vec2 p : {s.p0, s.p1, s.p2, s.p3}) {
            usable_ = usable_ && shared::in_range(p);
        }
        subpaths_.back().segments.push_back(s);
        at_ = to;
    }

    void close() {
        if (subpaths_.empty() || subpaths_.back().closed) {
            return;
        }
        if (at_.x != start_.x || at_.y != start_.y) {
            segment(at_, start_, start_);
        }
        if (!subpaths_.empty()) {
            subpaths_.back().closed = true;
        }
    }

    void paint(bool stroked) {
        std::vector<Subpath> parts = std::exchange(subpaths_, {});
        std::erase_if(parts, [](const Subpath& s) { return s.segments.empty(); });
        if (!std::exchange(usable_, true) || parts.empty()) {
            return;
        }
        // Off the page altogether: another page of a tiled pattern shows it.
        const Page& page = out_.pages.back();
        Vec2 low = parts[0].segments[0].p0;
        Vec2 high = low;
        for (const Subpath& s : parts) {
            for (const Cubic& c : s.segments) {
                for (const Vec2 p : {c.p0, c.p1, c.p2, c.p3}) {
                    low = {std::min(low.x, p.x), std::min(low.y, p.y)};
                    high = {std::max(high.x, p.x), std::max(high.y, p.y)};
                }
            }
        }
        if (high.x < 0.0 || high.y < 0.0 || low.x > page.width || low.y > page.height) {
            return;
        }
        const Matrix& m = state_.ctm;
        const double scale = std::sqrt(std::abs(m.a * m.d - m.b * m.c));
        LineKind kind{.layer = state_.layer,
                      .colour = stroked ? state_.stroke : state_.fill,
                      .filled = !stroked,
                      .shown = state_.shown};
        if (stroked) {
            kind.width = std::isfinite(scale * state_.width) ? scale * state_.width : 0.0;
            for (const double d : state_.dash) {
                kind.dash.push_back(scale * d);
            }
        }
        const auto same = std::ranges::find_if(
            out_.kinds, [&](const LineKind& other) { return kind.same_pen(other); });
        const auto index = static_cast<std::size_t>(same - out_.kinds.begin());
        if (same == out_.kinds.end()) {
            if (out_.kinds.size() >= max_kinds) {
                too_large_ = true;
                return;
            }
            out_.kinds.push_back(std::move(kind));
        }
        ++out_.kinds[index].count;
        out_.pages.back().paths.push_back({index, std::move(parts)});
    }

    void dash(const Value& pattern) {
        state_.dash.clear();
        for (const Value& v : pattern.items) {
            const double d = file_.number(v, 0.0);
            if (state_.dash.size() < 16 && d >= 0.0 && d < 1e6) {
                state_.dash.push_back(d);
            }
        }
        if (std::ranges::all_of(state_.dash, [](double d) { return d == 0.0; })) {
            state_.dash.clear();
        }
    }

    static void colour(std::array<double, 3>& to, const std::vector<double>& n) {
        const auto unit = [](double v) { return std::clamp(v, 0.0, 1.0); };
        if (n.size() == 1) {
            to.fill(unit(n[0]));
        } else if (n.size() == 3) {
            to = {unit(n[0]), unit(n[1]), unit(n[2])};
        } else if (n.size() == 4) {
            for (std::size_t i = 0; i < 3; ++i) {
                to.at(i) = (1.0 - unit(n[i])) * (1.0 - unit(n[3]));
            }
        }
    }

    // The layer an optional content group or membership names; one inside another is shown only
    // if both are.
    void layer(const Value& v, int depth = 0) {
        const Value& dict = file_.get(v);
        if (dict["Type"].named("OCMD") && depth < max_depth) {
            const std::vector<Value> groups = File::listed(
                file_.get(dict["OCGs"]).is(Type::array) ? file_.get(dict["OCGs"]) : dict["OCGs"]);
            if (!groups.empty()) {
                layer(groups[0], depth + 1);
            }
            return;
        }
        const Value& name = file_.get(dict["Name"]);
        if (name.is(Type::string)) {
            state_.layer = text_of(name.text);
        }
        if (v.is(Type::ref) && hidden_.contains(static_cast<std::int64_t>(v.number))) {
            state_.shown = false;
        }
    }

    void form(const Value& ref, const Value& around, int depth) {
        const Object* o = file_.object(ref);
        if (o == nullptr || !o->value["Subtype"].named("Form")) {
            return;
        }
        const std::optional<std::string> text = stream(ref);
        if (!text) {
            return;
        }
        const State before = state_;
        const std::vector<Value>& m = file_.get(o->value["Matrix"]).items;
        if (m.size() == 6) {
            std::array<double, 6> n{};
            for (std::size_t i = 0; i < 6; ++i) {
                n.at(i) = file_.number(m[i], 0.0);
            }
            state_.ctm = state_.ctm * Matrix{n[0], n[1], n[2], n[3], n[4], n[5]};
        }
        if (!o->value["OC"].is(Type::null)) {
            layer(o->value["OC"]);
        }
        const Value& own = file_.get(o->value["Resources"]);
        run(*text, own.is(Type::dict) ? own : around, depth + 1);
        state_ = before;
        subpaths_.clear();
    }

    // An inline picture: its bytes end at "EI" between spaces.
    static void skip_picture(Lexer& in, std::string_view text) {
        std::size_t at = text.find("ID", in.at());
        while (at != std::string_view::npos) {
            at = text.find("EI", at + 2);
            if (at != std::string_view::npos && is_space(text[at - 1]) &&
                (at + 2 >= text.size() || is_space(text[at + 2]))) {
                in.seek(at + 2);
                return;
            }
        }
        in.seek(text.size());
    }

    File& file_;
    Drawing& out_;
    std::set<std::int64_t> hidden_; // layers switched off
    State state_;
    std::vector<Subpath> subpaths_; // the path being drawn
    Vec2 start_;
    Vec2 at_;
    bool usable_ = true; // no point of the path is out of range
    std::size_t segments_ = 0;
    std::size_t operators_ = 0;
    bool warned_ = false;
    bool too_large_ = false;
};

// ---- Pages ------------------------------------------------------------------------------------

// What a page has of its own or from the nodes above it; null when nothing says.
struct PageNode {
    const Value* resources = nullptr;
    const Value* media = nullptr;
    const Value* crop = nullptr;
    const Value* rotate = nullptr;
};

void collect_pages(const File& file, const Value& ref, PageNode inherited,
                   std::set<std::int64_t>& seen,
                   std::vector<std::pair<const Value*, PageNode>>& out, int depth) {
    if (depth > max_depth || out.size() >= max_pages ||
        (ref.is(Type::ref) && !seen.insert(static_cast<std::int64_t>(ref.number)).second)) {
        return;
    }
    const Value& node = file.get(ref);
    const auto take = [&](const char* name, const Value*& to) {
        if (!node[name].is(Type::null)) {
            to = &node[name];
        }
    };
    take("Resources", inherited.resources);
    take("MediaBox", inherited.media);
    take("CropBox", inherited.crop);
    take("Rotate", inherited.rotate);
    const Value& kids = file.get(node["Kids"]);
    if (kids.is(Type::array)) {
        for (const Value& kid : kids.items) {
            collect_pages(file, kid, inherited, seen, out, depth + 1);
        }
    } else if (node.is(Type::dict)) {
        out.emplace_back(&node, inherited);
    }
}

struct Rectangle {
    Vec2 low, high;
};

std::optional<Rectangle> rectangle(const File& file, const Value& v) {
    const std::vector<Value>& n = file.get(v).items;
    if (n.size() != 4) {
        return std::nullopt;
    }
    std::array<double, 4> at{};
    for (std::size_t i = 0; i < 4; ++i) {
        at.at(i) = file.number(n[i], 0.0);
    }
    const Rectangle out{{std::min(at[0], at[2]), std::min(at[1], at[3])},
                        {std::max(at[0], at[2]), std::max(at[1], at[3])}};
    const bool good = out.high.x - out.low.x > 1e-3 && out.high.y - out.low.y > 1e-3 &&
                      std::ranges::all_of(at, [](double v) { return std::abs(v) < 1e7; });
    return good ? std::optional(out) : std::nullopt;
}

} // namespace

bool LineKind::same_pen(const LineKind& other) const {
    const auto near = [](double a, double b, double by) { return std::abs(a - b) <= by; };
    return layer == other.layer && filled == other.filled && shown == other.shown &&
           near(width, other.width, 0.01) &&
           std::ranges::equal(colour, other.colour,
                              [&](double a, double b) { return near(a, b, 0.01); }) &&
           std::ranges::equal(dash, other.dash,
                              [&](double a, double b) { return near(a, b, 0.05); });
}

std::optional<Drawing> read(std::string_view bytes, Message& error) {
    if (bytes.substr(0, 1024).find("%PDF-") == std::string_view::npos) {
        error = {"pdf_import.error.not_pdf", {}};
        return std::nullopt;
    }
    File file(bytes);
    if (file.locked()) {
        error = {"pdf_import.error.locked", {}};
        return std::nullopt;
    }
    const Value& catalogue = file.catalogue();
    std::set<std::int64_t> hidden;
    for (const Value& v :
         file.get(file.get(file.get(catalogue["OCProperties"])["D"])["OFF"]).items) {
        if (v.is(Type::ref)) {
            hidden.insert(static_cast<std::int64_t>(v.number));
        }
    }
    std::set<std::int64_t> seen;
    std::vector<std::pair<const Value*, PageNode>> pages;
    collect_pages(file, catalogue["Pages"], {}, seen, pages, 0);

    Drawing out;
    Interpreter interpreter(file, out, std::move(hidden));
    const Value unsaid;
    const auto said = [&unsaid](const Value* v) -> const Value& { return v ? *v : unsaid; };
    for (const auto& [page, given] : pages) {
        // What a viewer shows: the crop box, turned.
        Rectangle box =
            rectangle(file, said(given.media)).value_or(Rectangle{{0.0, 0.0}, {612.0, 792.0}});
        if (const std::optional<Rectangle> crop = rectangle(file, said(given.crop))) {
            const Rectangle both{
                {std::max(box.low.x, crop->low.x), std::max(box.low.y, crop->low.y)},
                {std::min(box.high.x, crop->high.x), std::min(box.high.y, crop->high.y)}};
            if (both.low.x < both.high.x && both.low.y < both.high.y) {
                box = both;
            }
        }
        const double unit =
            25.4 / 72.0 * std::clamp(file.number((*page)["UserUnit"], 1.0), 1e-3, 1e4);
        const Vec2 size = unit * (box.high - box.low);
        const Matrix to_mm{unit, 0.0, 0.0, unit, -unit * box.low.x, -unit * box.low.y};
        const double turned = file.number(said(given.rotate), 0.0);
        const auto quarter = static_cast<int>(std::lround(std::fmod(turned, 360.0) / 90.0) + 4) % 4;
        const std::array<Matrix, 4> turns{{{1.0, 0.0, 0.0, 1.0, 0.0, 0.0},
                                           {0.0, -1.0, 1.0, 0.0, 0.0, size.x},
                                           {-1.0, 0.0, 0.0, -1.0, size.x, size.y},
                                           {0.0, 1.0, -1.0, 0.0, size.y, 0.0}}};
        const bool sideways = quarter % 2 == 1;
        out.pages.push_back(
            {.width = sideways ? size.y : size.x, .height = sideways ? size.x : size.y});
        interpreter.page(file.get(said(given.resources)), (*page)["Contents"],
                         turns.at(static_cast<std::size_t>(quarter)) * to_mm);
    }
    if (file.too_large() || interpreter.too_large()) {
        error = {"pdf_import.error.too_complex", {}};
        return std::nullopt;
    }
    if (out.kinds.empty()) {
        error = {"pdf_import.error.no_lines", {}};
        return std::nullopt;
    }
    out.joined = join_on_marks(out);
    return out;
}

} // namespace fuail::io::pdf

#include "core/query.h"
#include <QBitArray>
#include <QDateTime>
#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <limits>

namespace sf {
namespace {
QString extension(const Entry &e) {
    const auto name = e.name();
    const int dot = name.lastIndexOf('.');
    return dot > 0 && !e.directory() ? name.mid(dot + 1).toString().toLower() : QString();
}
bool matchesType(const Entry &e, Type type) {
    if (type == Type::All)
        return true;
    if (type == Type::Folder)
        return e.directory();
    if (type == Type::File)
        return !e.directory();
    static const QStringList groups[] = {
        QStringLiteral("doc docx odt pdf txt md rtf csv xls xlsx ods ppt pptx odp wps et dps")
            .split(' '),
        QStringLiteral("png jpg jpeg gif bmp webp tiff tif svg heic").split(' '),
        QStringLiteral("mp3 ogg wav flac aac m4a").split(' '),
        QStringLiteral("mp4 mkv mov webm avi m4v").split(' '),
        QStringLiteral("zip tar gz bz2 xz 7z rar zst tgz").split(' ')};
    return !e.directory() && groups[int(type) - int(Type::Document)].contains(extension(e));
}
struct Part {
    QChar wildcard;
    QString literal;
};
using Match = std::function<bool(const Entry &)>;
QString normalized(const QString &s, bool exact) {
    return exact ? s.normalized(QString::NormalizationForm_C) : folded(s);
}

// A literal run can expand under case folding. A wildcard always steps over original NFC scalars.
bool glob(const QVector<Part> &parts, const QString &input, bool exact) {
    const auto chars = input.normalized(QString::NormalizationForm_C).toUcs4();
    QVector<int> bounds{0};
    QString key;
    for (uint ch : chars) {
        if (ch < 128 || (ch >= 0x4e00 && ch <= 0x9fff))
            key += QChar(ushort(!exact && ch >= 'A' && ch <= 'Z' ? ch + 32 : ch));
        else
            key += normalized(QString::fromUcs4(&ch, 1), exact);
        bounds.append(key.size());
    }
    QVector<char> reachable(chars.size() + 1);
    reachable[0] = 1;
    for (const auto &p : parts) {
        QVector<char> next(chars.size() + 1);
        if (p.wildcard == '*') {
            next = reachable;
            for (int i = 0; i < chars.size(); ++i)
                if (next[i] && chars[i] != '/')
                    next[i + 1] = 1;
        } else if (p.wildcard == '?') {
            for (int i = 0; i < chars.size(); ++i)
                if (reachable[i] && chars[i] != '/')
                    next[i + 1] = 1;
        } else {
            for (int i = 0; i < bounds.size(); ++i)
                if (reachable[i] && key.midRef(bounds[i], p.literal.size()) == p.literal) {
                    const int end = bounds[i] + p.literal.size();
                    auto it = std::lower_bound(bounds.cbegin() + i, bounds.cend(), end);
                    if (it != bounds.cend() && *it == end)
                        next[int(it - bounds.cbegin())] = 1;
                }
        }
        reachable.swap(next);
    }
    return reachable.last();
}
// A filename contains no separator. With one UTF-16 unit per original and folded scalar,
// the most recent star is the only backtracking point. Other spellings use glob above.
bool simpleGlob(const QVector<Part> &parts, QStringRef key) {
    int pos = 0, part = 0, star = -1, retry = 0;
    while (pos < key.size()) {
        if (part < parts.size()) {
            const auto &p = parts.at(part);
            if (p.wildcard == '*') {
                star = ++part;
                retry = pos;
                continue;
            }
            if (p.wildcard == '?') {
                ++part;
                ++pos;
                continue;
            }
            if (key.mid(pos, p.literal.size()) == p.literal) {
                pos += p.literal.size();
                ++part;
                continue;
            }
        }
        if (star < 0)
            return false;
        part = star;
        pos = ++retry;
    }
    while (part < parts.size() && parts.at(part).wildcard == '*')
        ++part;
    return part == parts.size();
}

// A separator prevents normalization across the parent/name boundary. Cache just the
// decision for each immutable directory block, never paths or rows across snapshots.
Match pathLiteral(const QString &needle, bool exact, int &budget) {
    enum Decision { MatchAll, CheckName, CheckPrefix, Reject };
    const int split = needle.lastIndexOf('/') + 1;
    return [needle, exact, split, prefix = needle.left(split), suffix = needle.mid(split),
            parents = QHash<const QString *, Decision>{}, &budget](const Entry &e) mutable {
        if (e.hasRawSpelling() || e.rawParent().isEmpty())
            return normalized(displayPath(e.path()), exact).contains(needle);
        const auto *parent = &e.parent();
        const auto known = parents.constFind(parent);
        Decision decision;
        if (known != parents.cend()) {
            decision = known.value();
        } else {
            auto base = normalized(*parent, exact);
            if (e.rawParent() != "/")
                base += '/';
            if (base.contains(needle))
                decision = MatchAll;
            else if (!split)
                decision = CheckName;
            else
                decision = base.endsWith(prefix) ? CheckPrefix : Reject;
            if (budget > 0) {
                parents.insert(parent, decision);
                --budget;
            }
        }
        if (decision == MatchAll || decision == Reject)
            return decision == MatchAll;
        if (exact) {
            const auto name = normalized(e.name().toString(), true);
            return decision == CheckPrefix ? name.startsWith(suffix) : name.contains(needle);
        }
        const auto name = e.nameKey();
        return decision == CheckPrefix ? name.startsWith(suffix) : name.contains(needle);
    };
}

struct Token {
    QChar op;
    QString word;
    QVector<bool> quoted;
    int pos = 0;
};
struct Instruction {
    QChar op;
    Match test;
    int jump = 0;
};
struct NameFilter {
    QString needle;
    bool includeComplex;
    bool path = false;
};
class Parser {
  public:
    Parser(const Search &s, QueryResult &r) : spec(s), out(r) {}
    QVector<NameFilter> filters;
    bool plainName = false;
    QVector<Instruction> compile() {
        lex();
        if (!out.error.isEmpty() || tokens.isEmpty())
            return {};
        andExpr(0);
        if (out.error.isEmpty() && at < tokens.size())
            fail("E_GROUP", tokens[at].pos);
        return code;
    }

  private:
    const Search &spec;
    QueryResult &out;
    QVector<Token> tokens;
    QVector<Instruction> code;
    bool positive = true;
    int at = 0;
    int parentBudget = 65536; // Shared across all path predicates of this one query.
    void fail(const char *err, int pos) {
        if (out.error.isEmpty()) {
            out.error = QString::fromLatin1(err);
            out.position = spec.text.left(pos).toUcs4().size() + 1;
        }
    }
    void lex() {
        const auto &s = spec.text;
        int i = 0;
        while (i < s.size()) {
            if (s[i].isSpace()) {
                ++i;
                continue;
            }
            Token t;
            t.pos = i;
            if (QStringLiteral("!|<>").contains(s[i])) {
                t.op = s[i++];
                tokens.append(t);
                continue;
            }
            bool quote = false;
            int quoteStart = i;
            while (i < s.size()) {
                const auto c = s[i];
                if (c == '"') {
                    if (quote && i + 1 < s.size() && s[i + 1] == '"') {
                        t.word += '"';
                        t.quoted.append(true);
                        i += 2;
                        continue;
                    }
                    if (!quote)
                        quoteStart = i;
                    quote = !quote;
                    ++i;
                    continue;
                }
                const bool comparison = (c == '<' || c == '>') &&
                                        t.word.compare("size:", Qt::CaseInsensitive) == 0 &&
                                        !t.quoted.contains(true);
                if (!quote && (c.isSpace() || (!comparison && QStringLiteral("!|<>").contains(c))))
                    break;
                t.word += c;
                t.quoted.append(quote);
                ++i;
            }
            if (quote) {
                fail("E_QUOTE", quoteStart);
                return;
            }
            tokens.append(t);
        }
    }
    QChar op() const {
        return at < tokens.size() ? tokens[at].op : QChar();
    }
    void andExpr(int depth) {
        orExpr(depth);
        while (at < tokens.size() && op() != '>' && out.error.isEmpty()) {
            const int branch = code.size();
            code.append(Instruction{'&', {}});
            orExpr(depth);
            code[branch].jump = code.size();
        }
    }
    void orExpr(int depth) {
        // A literal inside an alternative or a negation is not required of every hit.
        const int mark = filters.size();
        unary(depth);
        while (at < tokens.size() && op() == '|' && out.error.isEmpty()) {
            ++at;
            const int branch = code.size();
            code.append(Instruction{'|', {}});
            unary(depth);
            code[branch].jump = code.size();
            filters.resize(mark);
        }
    }
    void unary(int depth) {
        if (depth > 96 || at >= tokens.size()) {
            fail("E_OPERAND", at < tokens.size() ? tokens[at].pos : spec.text.size());
            return;
        }
        Token t = tokens[at++];
        if (t.op == '!') {
            const int mark = filters.size();
            positive = !positive;
            unary(depth + 1);
            filters.resize(mark);
            positive = !positive;
            code.append(Instruction{'!', {}});
            return;
        }
        if (t.op == '<') {
            andExpr(depth + 1);
            if (at >= tokens.size() || op() != '>')
                fail("E_GROUP", t.pos);
            else
                ++at;
            return;
        }
        if (!t.op.isNull()) {
            fail(t.op == '>' ? "E_GROUP" : "E_OPERAND", t.pos);
            return;
        }
        code.append(Instruction{{}, makeTerm(t)});
    }
    Match makeTerm(Token t) {
        QString role;
        int colon = t.word.indexOf(':');
        if (colon > 0 && !t.quoted.mid(0, colon + 1).contains(true)) {
            const QString prefix = t.word.left(colon).toLower();
            static const QStringList roles = {"ext", "size", "dm",   "case",
                                              "wfn", "path", "file", "folder"};
            if (roles.contains(prefix)) {
                role = prefix;
                t.word.remove(0, colon + 1);
                t.quoted.remove(0, colon + 1);
            }
        }
        if (role == "ext") {
            auto exts = t.word.toLower().split(';', QString::SkipEmptyParts);
            if (exts.size() == 1)
                filters.append({'.' + exts.first(), true});
            return [exts](const Entry &e) { return !e.directory() && exts.contains(extension(e)); };
        }
        if (role == "size") {
            static const QRegularExpression pattern("^(<=|>=|<|>|=)?([0-9]+)(kb|mb|gb)?$",
                                                    QRegularExpression::CaseInsensitiveOption);
            auto m = pattern.match(t.word);
            bool valid = false;
            const qint64 n = m.captured(2).toLongLong(&valid);
            const QString unit = m.captured(3).toLower();
            const qint64 mul = unit == "gb"   ? 1073741824
                               : unit == "mb" ? 1048576
                               : unit == "kb" ? 1024
                                              : 1;
            if (!m.hasMatch() || !valid || n > std::numeric_limits<qint64>::max() / mul) {
                fail("E_SIZE", t.pos);
                return {};
            }
            const qint64 bytes = n * mul;
            const QString cmp = m.captured(1);
            return [bytes, cmp](const Entry &e) {
                if (e.size < 0 || e.directory())
                    return false;
                if (cmp == "<")
                    return e.size < bytes;
                if (cmp == ">")
                    return e.size > bytes;
                if (cmp == "<=")
                    return e.size <= bytes;
                if (cmp == ">=")
                    return e.size >= bytes;
                return e.size == bytes;
            };
        }
        if (role == "dm") {
            const bool relative = t.word.compare("today", Qt::CaseInsensitive) == 0;
            out.relativeDate |= relative;
            auto day = relative ? spec.today : QDate::fromString(t.word, "yyyy-MM-dd");
            if (!day.isValid()) {
                fail("E_DATE", t.pos);
                return {};
            }
            return [day](const Entry &e) {
                return QDateTime::fromSecsSinceEpoch(e.modified).date() == day;
            };
        }
        const bool exact = role == "case" || spec.caseSensitive;
        const bool path = role == "path" || t.word.contains('/') || (spec.matchPath && role != "wfn");
        const QString needle = normalized(t.word, exact);
        QVector<Part> parts;
        QString literal;
        bool wildcard = false;
        for (int i = 0; i < t.word.size(); ++i) {
            QChar c = t.word[i];
            if (!t.quoted[i] && (c == '*' || c == '?')) {
                if (!literal.isEmpty()) {
                    parts.append(Part{{}, normalized(literal, exact)});
                    literal.clear();
                }
                parts.append(Part{c, {}});
                wildcard = true;
            } else
                literal += c;
        }
        if (!literal.isEmpty())
            parts.append(Part{{}, normalized(literal, exact)});
        if (positive && role != "path") {
            auto &terms = exact ? out.exactLiterals : out.literals;
            for (const auto &part : parts)
                if (!part.literal.isEmpty() && !terms.contains(part.literal))
                    terms.append(part.literal);
        }
        if (!path) {
            for (const auto &part : parts) {
                const auto key = exact ? folded(part.literal) : part.literal;
                if (!key.isEmpty())
                    filters.append({key, wildcard || exact});
            }
        }
        if (role.isEmpty() && !path && !exact && !wildcard) {
            plainName = !needle.isEmpty();
            if (needle.isEmpty())
                return [](const Entry &) { return true; };
            if (needle.size() <= 4) {
                return [needle](const Entry &e) {
                    const auto key = e.nameKey();
                    return std::search(key.begin(), key.end(), needle.cbegin(), needle.cend()) !=
                           key.end();
                };
            }
            return [needle](const Entry &e) { return e.nameKey().contains(needle); };
        }
        Match byPath;
        if (path && !wildcard && role != "wfn") {
            if (!exact && !needle.isEmpty())
                filters.append({needle, true, true});
            byPath = pathLiteral(needle, exact, parentBudget);
        }
        return [role, exact, path, needle, parts, wildcard, byPath](const Entry &e) {
            if ((role == "file" && e.directory()) || (role == "folder" && !e.directory()))
                return false;
            if (!wildcard && !exact && !path) {
                const auto key = e.nameKey();
                return role == "wfn" ? key == needle : key.contains(needle);
            }
            if (byPath)
                return byPath(e);
            if (wildcard && !path && simpleSpelling(e.name()) && !e.name().contains('/'))
                return simpleGlob(parts, exact ? e.name() : e.nameKey());
            const QString value = path ? displayPath(e.path()) : e.name().toString();
            if (wildcard)
                return glob(parts, value, exact);
            const QString key = normalized(value, exact);
            return role == "wfn" ? key == needle : key.contains(needle);
        };
    }
};
enum class Selection { All, Subset, Cancelled };

// In a full snapshot every path consists of a recorded parent, a separator, and a
// basename. Use the same raw parent lookup as directory reconciliation. Avoid building
// a second large result for broad parent matches. Previews always use the normal matcher.
Selection pathCandidates(const Catalog &c, const QString &needle, QVector<int> &rows, const Cancel &cancel) {
    const int count = c.entries.size();
    if (!c.parentsIndexed || count < 32768)
        return Selection::All;
    const int limit = qMin(4096, count / 128);
    const auto prefix = needle.left(needle.lastIndexOf('/') + 1);
    QHash<QByteArray, QVector<int>> parents;
    int seen = 0;
    for (const auto *directories : {&c.rootIds, &c.directories}) {
        for (auto it = directories->cbegin(); it != directories->cend(); ++it) {
            if (!(seen++ % 128) && cancel && cancel())
                return Selection::Cancelled;
            auto base = folded(displayPath(it.key()));
            if (it.key() != "/")
                base += '/';
            if (base.contains(needle) || (!prefix.isEmpty() && base.endsWith(prefix))) {
                parents.insert(it.key(), {});
                if (parents.size() > limit)
                    return Selection::All;
            }
        }
    }
    if (!c.entries.collectRows(parents, cancel))
        return Selection::Cancelled;
    // A match without '/' may also lie entirely in the basename. Include non-round-
    // tripping names so that the full decoder decides on escapes and UTF-8 BOMs.
    if (prefix.isEmpty() && !c.entries.matchingNames(needle, rows, cancel, true))
        return Selection::Cancelled;
    if (parents.isEmpty())
        return Selection::Subset;
    QBitArray selected(count);
    const auto add = [&](const QVector<int> &source) {
        for (int i = 0; i < source.size(); ++i) {
            if (!(i % 2048) && cancel && cancel())
                return false;
            selected.setBit(source.at(i));
        }
        return true;
    };
    if (!add(rows))
        return Selection::Cancelled;
    for (const auto &group : qAsConst(parents))
        if (!add(group))
            return Selection::Cancelled;
    rows.clear();
    for (int i = 0; i < count; ++i) {
        if (!(i % 2048) && cancel && cancel())
            return Selection::Cancelled;
        if (selected.testBit(i))
            rows.append(i);
    }
    return Selection::Subset;
}

// Only mandatory, positive filename fragments can narrow a query. Two scans bound
// work and scratch even for very long expressions. The final predicates stay authoritative.
Selection candidates(const Catalog &catalog, const QVector<NameFilter> &filters, QVector<int> &rows,
                const Cancel &cancel) {
    const auto &entries = catalog.entries;
    const NameFilter *first = nullptr, *second = nullptr, *path = nullptr;
    for (const auto &f : filters) {
        if (f.path) {
            if (!path || path->needle.size() < f.needle.size())
                path = &f;
            continue;
        }
        if (first && f.needle == first->needle)
            continue;
        if (!first || f.needle.size() > first->needle.size()) {
            second = first;
            first = &f;
        } else if (!second || f.needle.size() > second->needle.size()) {
            second = &f;
        }
    }
    if (path) {
        const auto result = pathCandidates(catalog, path->needle, rows, cancel);
        if (result != Selection::All)
            return result;
    }
    if (!first)
        return Selection::All;
    if (!entries.matchingNames(first->needle, rows, cancel, first->includeComplex))
        return Selection::Cancelled;
    if (!second || rows.size() < 4096 || rows.size() < entries.size() / 64)
        return Selection::Subset;
    QVector<int> other;
    if (!entries.matchingNames(second->needle, other, cancel, second->includeComplex))
        return Selection::Cancelled;
    int a = 0, b = 0, count = 0;
    unsigned comparisons = 0;
    while (a < rows.size() && b < other.size()) {
        if (!(++comparisons % 1024) && cancel && cancel())
            return Selection::Cancelled;
        if (rows.at(a) < other.at(b))
            ++a;
        else if (rows.at(a) > other.at(b))
            ++b;
        else {
            rows[count++] = rows.at(a++);
            ++b;
        }
    }
    rows.resize(count);
    return Selection::Subset;
}

bool evaluate(const QVector<Instruction> &code, const Entry &e) {
    bool hit = true;
    for (int i = 0; i < code.size();) {
        const auto &ins = code.at(i++);
        if (ins.op.isNull())
            hit = ins.test(e);
        else if (ins.op == '!')
            hit = !hit;
        else if ((ins.op == '&' && !hit) || (ins.op == '|' && hit))
            i = ins.jump;
    }
    return hit;
}
} // namespace

QueryResult search(const Catalog &c, const Search &spec, const Cancel &cancel, const SearchProgress &progress) {
    QueryResult result;
    Parser parser(spec, result);
    const auto code = parser.compile();
    if (!result.error.isEmpty())
        return result;
    const bool single = code.size() == 1;
    const auto matches = [&](const Entry &e) {
        return matchesType(e, spec.type) && (single ? code.first().test(e) : evaluate(code, e));
    };
    auto &rows = result.rows;
    const auto selection = candidates(c, parser.filters, rows, cancel);
    if (selection == Selection::Cancelled) {
        result.cancelled = true;
        return result;
    }
    const auto checkpoint = [&](int done, int total) {
        if (cancel && cancel()) {
            result.cancelled = true;
            return false;
        }
        if (progress && !(done % 2048))
            progress(SearchPhase::Matching, done, total);
        return true;
    };
    if (selection == Selection::Subset) {
        if (!(single && parser.plainName && spec.type == Type::All)) {
            int count = 0;
            for (int i = 0; i < rows.size(); ++i) {
                if (!(i % 128) && !checkpoint(i, rows.size()))
                    return result;
                const int row = rows.at(i);
                if (matches(c.entries[row]))
                    rows[count++] = row;
            }
            rows.resize(count);
        }
    } else {
        if (code.isEmpty() && spec.type == Type::All)
            rows.reserve(c.entries.size());
        int i = 0;
        for (const auto &e : c.entries) {
            if (!(i % 128) && !checkpoint(i, c.entries.size()))
                return result;
            if (matches(e))
                rows.append(i);
            ++i;
        }
    }
    if (c.nameOrdered && spec.order == Order::Name && !spec.descending)
        return result;
    if (progress)
        progress(SearchPhase::Sorting, 0, rows.size());
    result.cancelled = !sortRows(c, spec.order, spec.descending, result.rows, cancel);
    return result;
}
QString errorMessage(const QueryResult &r) {
    static const QHash<QString, QString> errors = {{"E_QUOTE", "双引号未闭合"},
                                                   {"E_OPERAND", "缺少搜索词或表达式过深"},
                                                   {"E_GROUP", "分组标记不匹配"},
                                                   {"E_SIZE", "大小条件无效"},
                                                   {"E_DATE", "日期无效"}};
    return QStringLiteral("%1 · 第 %2 个字符 (%3)")
        .arg(errors.value(r.error), QString::number(r.position), r.error);
}
} // namespace sf

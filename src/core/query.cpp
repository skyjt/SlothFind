#include "core/query.h"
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
struct Token {
    QChar op;
    QString word;
    QVector<bool> quoted;
    int pos = 0;
};
struct Instruction {
    QChar op;
    Match test;
};
class Parser {
  public:
    Parser(const Search &s, QueryResult &r) : spec(s), out(r) {}
    QString nameLiteral;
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
            orExpr(depth);
            code.append(Instruction{'&', {}});
        }
    }
    void orExpr(int depth) {
        unary(depth);
        while (at < tokens.size() && op() == '|' && out.error.isEmpty()) {
            ++at;
            unary(depth);
            code.append(Instruction{'|', {}});
        }
    }
    void unary(int depth) {
        if (depth > 96 || at >= tokens.size()) {
            fail("E_OPERAND", at < tokens.size() ? tokens[at].pos : spec.text.size());
            return;
        }
        Token t = tokens[at++];
        if (t.op == '!') {
            positive = !positive;
            unary(depth + 1);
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
            auto day = t.word.compare("today", Qt::CaseInsensitive) == 0
                           ? spec.today
                           : QDate::fromString(t.word, "yyyy-MM-dd");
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
        if (role.isEmpty() && !path && !exact && !wildcard) {
            nameLiteral = needle;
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
        return [role, exact, path, needle, parts, wildcard](const Entry &e) {
            if ((role == "file" && e.directory()) || (role == "folder" && !e.directory()))
                return false;
            if (!wildcard && !exact && !path) {
                const auto key = e.nameKey();
                return role == "wfn" ? key == needle : key.contains(needle);
            }
            const QString value = path ? displayPath(e.path()) : e.name().toString();
            if (wildcard)
                return glob(parts, value, exact);
            const QString key = normalized(value, exact);
            return role == "wfn" ? key == needle : key.contains(needle);
        };
    }
};
} // namespace

QueryResult search(const Catalog &c, const Search &spec, const Cancel &cancel) {
    QueryResult result;
    Parser parser(spec, result);
    const auto code = parser.compile();
    if (!result.error.isEmpty())
        return result;
    QVector<char> stack;
    stack.reserve(code.size());
    const bool single = code.size() == 1 && code.first().op.isNull();
    if (single && spec.type == Type::All && !parser.nameLiteral.isEmpty()) {
        result.cancelled = !c.entries.matchingNames(parser.nameLiteral, result.rows, cancel);
        if (!result.cancelled && !(c.nameOrdered && spec.order == Order::Name && !spec.descending))
            result.cancelled = !sortRows(c, spec.order, spec.descending, result.rows, cancel);
        return result;
    }
    if (code.isEmpty() && spec.type == Type::All)
        result.rows.reserve(c.entries.size());
    auto entry = c.entries.cbegin();
    for (int i = 0; entry != c.entries.cend(); ++i, ++entry) {
        if (!(i % 128) && cancel && cancel()) {
            result.cancelled = true;
            return result;
        }
        const auto &e = *entry;
        if (spec.type != Type::All && !matchesType(e, spec.type))
            continue;
        if (code.isEmpty() || single) {
            if (code.isEmpty() || code.first().test(e))
                result.rows.append(i);
            continue;
        }
        stack.clear();
        for (const auto &ins : code) {
            if (ins.op.isNull())
                stack.append(ins.test(e));
            else if (ins.op == '!')
                stack.last() = !stack.last();
            else {
                const bool b = stack.takeLast();
                stack.last() = ins.op == '|' ? (stack.last() || b) : (stack.last() && b);
            }
        }
        if (stack.last())
            result.rows.append(i);
    }
    if (c.nameOrdered && spec.order == Order::Name && !spec.descending)
        return result;
    result.cancelled = !sortRows(c, spec.order, spec.descending, result.rows, cancel);
    return result;
}
namespace {
int primaryOrder(const Entry &a, const Entry &b, Order field, bool descending) {
    auto cmp = [](const auto &l, const auto &r) { return l < r ? -1 : r < l ? 1 : 0; };
    int result = 0;
    switch (field) {
    case Order::Name:
        result = cmp(a.nameKey(), b.nameKey());
        break;
    case Order::Parent:
        result = cmp(a.parent(), b.parent());
        break;
    case Order::Modified: result = cmp(a.modified, b.modified); break;
    case Order::Size:
        if ((a.size < 0) != (b.size < 0))
            return a.size >= 0 ? -1 : 1;
        result = cmp(a.size, b.size);
        break;
    }
    return descending ? -result : result;
}
}
bool resultBefore(const Entry &a, const Entry &b, const Search &order) {
    const int primary = primaryOrder(a, b, order.order, order.descending);
    return primary ? primary < 0 : nameBefore(a, b);
}
bool sortRows(const Catalog &c, Order field, bool descending, QVector<int> &rows,
              const Cancel &cancel) {
    // Throw only within this unpublished result, so an obsolete large sort can be abandoned.
    struct Obsolete {};
    unsigned comparisons = 0;
    try {
        std::sort(rows.begin(), rows.end(), [&](int left, int right) {
            if (!(++comparisons % 1024) && cancel && cancel())
                throw Obsolete{};
            const auto &a = c.entries[left], &b = c.entries[right];
            const int order = primaryOrder(a, b, field, descending);
            if (order)
                return order < 0;
            return c.nameOrdered ? left < right : nameBefore(a, b);
        });
    } catch (const Obsolete &) {
        rows.clear();
        return false;
    }
    return true;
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

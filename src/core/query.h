#pragma once
#include "core/catalog.h"
#include <QDate>
#include <functional>
namespace sf {
enum class Type { All, File, Folder, Document, Image, Audio, Video, Archive };
enum class Order { Name, Parent, Size, Modified };
struct Search {
    QString text;
    Type type = Type::All;
    Order order = Order::Name;
    bool descending = false;
    bool matchPath = false;
    bool caseSensitive = false;
    QDate today = QDate::currentDate();
};
struct QueryResult {
    QVector<int> rows;
    QStringList literals, exactLiterals;
    QString error;
    int position = 0; // One-based Unicode code point.
    bool cancelled = false;
    bool relativeDate = false;
};
enum class SearchPhase { Matching, Sorting };
// Synchronous on the calling thread. Counts describe the current phase only.
using SearchProgress = std::function<void(SearchPhase, int, int)>;
QueryResult search(const Catalog &catalog, const Search &spec, const Cancel &cancel = {},
                   const SearchProgress &progress = {});
bool resultBefore(const Entry &a, const Entry &b, const Search &order);
// Optional boundaries of equal keys in this exact permutation. Unknown sizes stay
// in the suffix after the last boundary. Empty means to compare rows on reversal.
struct SortGroups {
    QVector<int> ends;
    QVector<int> source; // Shared Qt storage. A changed permutation must use the comparison path.
    Order field = Order::Name;
};
bool sortRows(const Catalog &catalog, Order field, bool descending, QVector<int> &rows,
              const Cancel &cancel = {}, SortGroups *groups = nullptr);
// Toggle an already sorted column, retaining ascending name ties and keeping unknown sizes last.
bool reverseRows(const Catalog &catalog, Order field, QVector<int> &rows, const Cancel &cancel = {},
                 const SortGroups &groups = {});
QString errorMessage(const QueryResult &result);
} // namespace sf

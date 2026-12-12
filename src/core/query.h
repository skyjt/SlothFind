#pragma once
#include "core/catalog.h"
#include <QDate>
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
QueryResult search(const Catalog &catalog, const Search &spec, const Cancel &cancel = {});
bool resultBefore(const Entry &a, const Entry &b, const Search &order);
bool sortRows(const Catalog &catalog, Order field, bool descending, QVector<int> &rows,
              const Cancel &cancel = {});
// Toggle an already sorted column, retaining ascending name ties and keeping unknown sizes last.
bool reverseRows(const Catalog &catalog, Order field, QVector<int> &rows, const Cancel &cancel = {});
QString errorMessage(const QueryResult &result);
} // namespace sf

#pragma once
//
// Photoshop's descriptor format: the keyed value tree that the type tool's block, layer styles and
// adjustment blocks are all written in. Only the reading side is needed here.
//
// The shape follows Adobe's *Photoshop File Formats Specification*: a version, an optional class
// name and identifier, a count, then `count` entries of a key, a four-character type and a value.
// Keys are either a four-character code (a length of zero introduces one) or a length-prefixed
// string; text is counted in UTF-16 code units and stored big endian.

#include <QByteArray>
#include <QHash>
#include <QRectF>
#include <QString>
#include <QVector>

#include <optional>

namespace comp {

/// One value in a descriptor. Anything this reader does not model keeps its type name in `text`, so
/// a block can still be walked without understanding every value in it.
struct DescriptorValue {
    enum class Kind { Number, Text, Enumeration, Boolean, Data, Descriptor, List, Other };

    Kind kind = Kind::Other;
    double number = 0;
    QString text;
    QByteArray data;
    QHash<QString, DescriptorValue> items; // Descriptor
    QVector<DescriptorValue> list;         // List
    bool boolean = false;
};

class PhotoDescriptor {
public:
    const QHash<QString, DescriptorValue> &items() const { return m_items; }
    bool isEmpty() const { return m_items.isEmpty(); }
    bool contains(const QString &key) const { return m_items.contains(key); }
    /// Adds an entry; the reader fills a descriptor through this.
    void insert(const QString &key, const DescriptorValue &value) { m_items.insert(key, value); }

    const DescriptorValue *value(const QString &key) const;
    std::optional<QString> string(const QString &key) const;
    std::optional<double> number(const QString &key) const;
    std::optional<bool> boolean(const QString &key) const;
    /// The name of an enumeration value, as `Ornt` gives "Hrzn" or "Vrtc".
    std::optional<QString> enumeration(const QString &key) const;
    std::optional<QByteArray> data(const QString &key) const;
    std::optional<PhotoDescriptor> descriptor(const QString &key) const;
    std::optional<QVector<DescriptorValue>> list(const QString &key) const;
    /// A rectangle written as `Left`, `Top `, `Rght` and `Btom ` numbers inside a nested descriptor.
    std::optional<QRectF> rect(const QString &key) const;

private:
    friend bool readDescriptor(const QByteArray &, int &, bool, PhotoDescriptor *);
    QHash<QString, DescriptorValue> m_items;
};

/// Reads a descriptor at `offset`, leaving it past what was read. With `versioned` the leading 16
/// that the type tool's blocks begin with is expected first.
bool readDescriptor(const QByteArray &bytes, int &offset, bool versioned, PhotoDescriptor *out);

/// The key a descriptor entry uses: four characters, or a length-prefixed longer name.
bool readDescriptorKey(const QByteArray &bytes, int &offset, QString *out);
/// A Photoshop unicode string: a count in code units, then that many big-endian UTF-16 units.
bool readDescriptorUnicode(const QByteArray &bytes, int &offset, QString *out);

} // namespace comp

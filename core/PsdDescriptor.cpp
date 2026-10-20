#include "PsdDescriptor.h"

#include <QStringDecoder>

#include <cstring>

namespace comp {
namespace {

constexpr int kMaxEntries = 10000;
constexpr int kMaxTextUnits = 1000000;
constexpr int kMaxDataLength = 8000000;

/// A cursor over the block being read, so every field reads through one place.
struct Cursor {
    const QByteArray &bytes;
    int offset = 0;

    bool remaining(int count) const { return count >= 0 && offset + count <= bytes.size(); }
    bool skip(int count)
    {
        if (!remaining(count))
            return false;
        offset += count;
        return true;
    }
    bool u8(quint8 *out)
    {
        if (!skip(1))
            return false;
        *out = quint8(bytes.at(offset - 1));
        return true;
    }
    bool u16(quint16 *out)
    {
        if (!remaining(2))
            return false;
        *out = quint16((quint8(bytes.at(offset)) << 8) | quint8(bytes.at(offset + 1)));
        offset += 2;
        return true;
    }
    bool u32(quint32 *out)
    {
        if (!remaining(4))
            return false;
        quint32 value = 0;
        for (int index = 0; index < 4; ++index)
            value = (value << 8) | quint8(bytes.at(offset + index));
        *out = value;
        offset += 4;
        return true;
    }
    bool i32(qint32 *out)
    {
        quint32 raw = 0;
        if (!u32(&raw))
            return false;
        *out = qint32(raw);
        return true;
    }
    bool f64(double *out)
    {
        if (!remaining(8))
            return false;
        quint64 bits = 0;
        for (int index = 0; index < 8; ++index)
            bits = (bits << 8) | quint8(bytes.at(offset + index));
        offset += 8;
        double value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        *out = value;
        return true;
    }
    bool raw(int count, QByteArray *out)
    {
        if (!remaining(count))
            return false;
        *out = bytes.mid(offset, count);
        offset += count;
        return true;
    }
    /// Four characters, as every key and type in a descriptor is written.
    bool fourCc(QString *out)
    {
        QByteArray four;
        if (!raw(4, &four))
            return false;
        *out = QString::fromLatin1(four);
        return true;
    }
};

bool readValue(Cursor &cursor, const QString &type, DescriptorValue *out);

bool readDescriptorBody(Cursor &cursor, PhotoDescriptor *out)
{
    QString name, identifier;
    if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name))
        return false;
    if (!readDescriptorKey(cursor.bytes, cursor.offset, &identifier))
        return false;
    quint32 count = 0;
    if (!cursor.u32(&count) || count > quint32(kMaxEntries))
        return false;
    for (quint32 index = 0; index < count; ++index) {
        QString key, type;
        if (!readDescriptorKey(cursor.bytes, cursor.offset, &key))
            return false;
        if (!cursor.fourCc(&type))
            return false;
        DescriptorValue value;
        if (!readValue(cursor, type, &value))
            return false;
        out->insert(key, value);
    }
    return true;
}

bool readReference(Cursor &cursor)
{
    quint32 count = 0;
    if (!cursor.u32(&count) || count > quint32(kMaxEntries))
        return false;
    for (quint32 index = 0; index < count; ++index) {
        QString type;
        if (!cursor.fourCc(&type))
            return false;
        if (type == QLatin1String("prop")) {
            QString name, classId;
            if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name))
                return false;
            if (!cursor.fourCc(&classId))
                return false;
            QString key;
            if (!readDescriptorKey(cursor.bytes, cursor.offset, &key))
                return false;
        } else if (type == QLatin1String("Clss")) {
            QString name;
            if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name))
                return false;
            QString classId;
            if (!cursor.fourCc(&classId))
                return false;
        } else if (type == QLatin1String("Enmr")) {
            QString name, classId, value, kind;
            if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name))
                return false;
            if (!cursor.fourCc(&classId) || !cursor.fourCc(&value) || !cursor.fourCc(&kind))
                return false;
        } else if (type == QLatin1String("Idnt") || type == QLatin1String("indx")) {
            if (!cursor.skip(4))
                return false;
        } else if (type == QLatin1String("nm  ")) {
            QString name;
            if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name))
                return false;
        } else if (type == QLatin1String("rele")) {
            if (!cursor.skip(4))
                return false;
        } else {
            return false;
        }
    }
    return true;
}

bool readValue(Cursor &cursor, const QString &type, DescriptorValue *out)
{
    if (type == QLatin1String("doub")) {
        if (!cursor.f64(&out->number))
            return false;
        out->kind = DescriptorValue::Kind::Number;
        return true;
    }
    if (type == QLatin1String("UntF")) {
        QString unit;
        if (!cursor.fourCc(&unit) || !cursor.f64(&out->number))
            return false;
        out->kind = DescriptorValue::Kind::Number;
        return true;
    }
    if (type == QLatin1String("long")) {
        qint32 number = 0;
        if (!cursor.i32(&number))
            return false;
        out->number = number;
        out->kind = DescriptorValue::Kind::Number;
        return true;
    }
    if (type == QLatin1String("comp")) {
        QByteArray raw;
        if (!cursor.raw(8, &raw))
            return false;
        quint64 bits = 0;
        for (char byte : raw)
            bits = (bits << 8) | quint8(byte);
        out->number = double(qint64(bits));
        out->kind = DescriptorValue::Kind::Number;
        return true;
    }
    if (type == QLatin1String("bool")) {
        quint8 value = 0;
        if (!cursor.u8(&value))
            return false;
        out->boolean = value != 0;
        out->kind = DescriptorValue::Kind::Boolean;
        return true;
    }
    if (type == QLatin1String("TEXT")) {
        if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &out->text))
            return false;
        out->kind = DescriptorValue::Kind::Text;
        return true;
    }
    if (type == QLatin1String("enum")) {
        QString enumType, name;
        if (!cursor.fourCc(&enumType) || !cursor.fourCc(&name))
            return false;
        out->text = name;
        out->kind = DescriptorValue::Kind::Enumeration;
        return true;
    }
    if (type == QLatin1String("tdta")) {
        quint32 length = 0;
        if (!cursor.u32(&length) || length > quint32(kMaxDataLength))
            return false;
        if (!cursor.raw(int(length), &out->data))
            return false;
        out->kind = DescriptorValue::Kind::Data;
        return true;
    }
    if (type == QLatin1String("Objc") || type == QLatin1String("GlbO")) {
        PhotoDescriptor nested;
        if (!readDescriptorBody(cursor, &nested))
            return false;
        out->items = nested.items();
        out->kind = DescriptorValue::Kind::Descriptor;
        return true;
    }
    if (type == QLatin1String("VlLs")) {
        quint32 count = 0;
        if (!cursor.u32(&count) || count > quint32(kMaxEntries))
            return false;
        for (quint32 index = 0; index < count; ++index) {
            QString itemType;
            if (!cursor.fourCc(&itemType))
                return false;
            DescriptorValue item;
            if (!readValue(cursor, itemType, &item))
                return false;
            out->list.push_back(item);
        }
        out->kind = DescriptorValue::Kind::List;
        return true;
    }
    if (type == QLatin1String("alis")) {
        quint32 length = 0;
        if (!cursor.u32(&length) || length > quint32(kMaxDataLength))
            return false;
        return cursor.skip(int(length));
    }
    if (type == QLatin1String("obj ")) {
        if (!readReference(cursor))
            return false;
        out->kind = DescriptorValue::Kind::Other;
        return true;
    }
    if (type == QLatin1String("type") || type == QLatin1String("GlbC")) {
        QString name, classId;
        if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name) || !cursor.fourCc(&classId))
            return false;
        out->kind = DescriptorValue::Kind::Other;
        return true;
    }
    if (type == QLatin1String("ObAr")) {
        // An array with its own metadata: the count, then the class ids, then the values.
        QString name, classId;
        if (!readDescriptorUnicode(cursor.bytes, cursor.offset, &name) || !cursor.fourCc(&classId))
            return false;
        quint32 count = 0;
        if (!cursor.u32(&count) || count > quint32(kMaxEntries))
            return false;
        for (quint32 index = 0; index < count; ++index) {
            QString itemClass;
            if (!cursor.fourCc(&itemClass))
                return false;
        }
        for (quint32 index = 0; index < count; ++index) {
            QString itemType;
            if (!cursor.fourCc(&itemType))
                return false;
            DescriptorValue item;
            if (!readValue(cursor, itemType, &item))
                return false;
            out->list.push_back(item);
        }
        out->kind = DescriptorValue::Kind::List;
        return true;
    }
    out->kind = DescriptorValue::Kind::Other;
    return false;
}

} // namespace

bool readDescriptorKey(const QByteArray &bytes, int &offset, QString *out)
{
    Cursor cursor{ bytes, offset };
    quint32 length = 0;
    if (!cursor.u32(&length))
        return false;
    if (length == 0) {
        QString fourCc;
        if (!cursor.fourCc(&fourCc))
            return false;
        *out = fourCc;
    } else {
        if (length > quint32(kMaxEntries))
            return false;
        QByteArray raw;
        if (!cursor.raw(int(length), &raw))
            return false;
        *out = QString::fromLatin1(raw);
    }
    offset = cursor.offset;
    return true;
}

bool readDescriptorUnicode(const QByteArray &bytes, int &offset, QString *out)
{
    Cursor cursor{ bytes, offset };
    quint32 count = 0;
    if (!cursor.u32(&count) || count > quint32(kMaxTextUnits))
        return false;
    QByteArray raw;
    if (!cursor.raw(int(count) * 2, &raw))
        return false;
    // The terminating zero unit comes along in the count, and QStringDecoder leaves it as a null.
    const QString decoded = QStringDecoder(QStringDecoder::Utf16BE).decode(raw);
    *out = decoded.left(decoded.indexOf(QChar(0)) < 0 ? decoded.size() : decoded.indexOf(QChar(0)));
    offset = cursor.offset;
    return true;
}

bool readDescriptor(const QByteArray &bytes, int &offset, bool versioned, PhotoDescriptor *out)
{
    Cursor cursor{ bytes, offset };
    if (versioned) {
        quint32 version = 0;
        if (!cursor.u32(&version) || version != 16)
            return false;
    }
    if (!readDescriptorBody(cursor, out))
        return false;
    offset = cursor.offset;
    return true;
}

const DescriptorValue *PhotoDescriptor::value(const QString &key) const
{
    const auto found = m_items.constFind(key);
    return found == m_items.constEnd() ? nullptr : &found.value();
}

std::optional<QString> PhotoDescriptor::string(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (item && item->kind == DescriptorValue::Kind::Text)
        return item->text;
    return std::nullopt;
}

std::optional<double> PhotoDescriptor::number(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (item && item->kind == DescriptorValue::Kind::Number)
        return item->number;
    return std::nullopt;
}

std::optional<bool> PhotoDescriptor::boolean(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (item && item->kind == DescriptorValue::Kind::Boolean)
        return item->boolean;
    return std::nullopt;
}

std::optional<QString> PhotoDescriptor::enumeration(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (item && item->kind == DescriptorValue::Kind::Enumeration)
        return item->text;
    return std::nullopt;
}

std::optional<QByteArray> PhotoDescriptor::data(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (item && item->kind == DescriptorValue::Kind::Data)
        return item->data;
    return std::nullopt;
}

std::optional<PhotoDescriptor> PhotoDescriptor::descriptor(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (!item || item->kind != DescriptorValue::Kind::Descriptor)
        return std::nullopt;
    PhotoDescriptor nested;
    nested.m_items = item->items;
    return nested;
}

std::optional<QVector<DescriptorValue>> PhotoDescriptor::list(const QString &key) const
{
    const DescriptorValue *item = value(key);
    if (!item || item->kind != DescriptorValue::Kind::List)
        return std::nullopt;
    return item->list;
}

std::optional<QRectF> PhotoDescriptor::rect(const QString &key) const
{
    const auto nested = descriptor(key);
    if (!nested)
        return std::nullopt;
    const auto side = [&nested](const QString &name) {
        if (const auto exact = nested->number(name))
            return exact;
        return nested->number(name.trimmed());
    };
    const auto left = side(QStringLiteral("Left"));
    const auto top = side(QStringLiteral("Top "));
    const auto right = side(QStringLiteral("Rght"));
    const auto bottom = side(QStringLiteral("Btom"));
    if (!left || !top || !right || !bottom)
        return std::nullopt;
    return QRectF(QPointF(*left, *top), QPointF(*right, *bottom));
}

} // namespace comp

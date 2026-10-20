#include "EngineData.h"

#include <QStringDecoder>

namespace comp {
namespace {

constexpr int kMaxDepth = 64;

/// A cursor over the block, with the subset's grammar.
class EngineReader {
public:
    explicit EngineReader(const QByteArray &bytes) : m_bytes(bytes) {}

    void seek(int at) { m_index = at; }
    bool atEnd() const { return m_index >= m_bytes.size(); }
    char peek(int ahead = 0) const
    {
        const int at = m_index + ahead;
        return at < m_bytes.size() ? m_bytes.at(at) : '\0';
    }

    void skipWhitespace()
    {
        while (!atEnd()) {
            const char byte = peek();
            if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r')
                ++m_index;
            else
                break;
        }
    }

    bool take(const char *word, int length)
    {
        if (m_index + length > m_bytes.size())
            return false;
        if (m_bytes.mid(m_index, length) != QByteArray(word, length))
            return false;
        m_index += length;
        return true;
    }

    std::optional<EngineValue> parseValue(int depth = 0)
    {
        if (depth > kMaxDepth)
            return std::nullopt;
        skipWhitespace();
        if (atEnd())
            return std::nullopt;
        const char byte = peek();
        if (byte == '<') {
            if (peek(1) == '<')
                return parseDictionary(depth);
            return parseHexString();
        }
        if (byte == '[')
            return parseArray(depth);
        if (byte == '(')
            return parseString();
        if (byte == '/') {
            ++m_index;
            return EngineValue::makeString(readToken());
        }
        if (byte == '-' || byte == '+' || byte == '.' || (byte >= '0' && byte <= '9'))
            return parseNumber();
        if (take("true", 4))
            return EngineValue::makeBoolean(true);
        if (take("false", 5))
            return EngineValue::makeBoolean(false);
        if (take("null", 4))
            return EngineValue::makeString(QString());
        return std::nullopt;
    }

private:
    std::optional<EngineValue> parseDictionary(int depth)
    {
        if (!take("<<", 2))
            return std::nullopt;
        EngineValue value = EngineValue::makeDictionary();
        while (true) {
            skipWhitespace();
            if (atEnd() || peek() == '>')
                break;
            if (peek() != '/')
                return std::nullopt;
            ++m_index;
            const QString key = readToken();
            auto item = parseValue(depth + 1);
            if (!item)
                return std::nullopt;
            value.insert(key, *item);
        }
        if (!take(">>", 2))
            return std::nullopt;
        return value;
    }

    std::optional<EngineValue> parseArray(int depth)
    {
        if (!take("[", 1))
            return std::nullopt;
        EngineValue value = EngineValue::makeArray();
        while (true) {
            skipWhitespace();
            if (atEnd() || peek() == ']')
                break;
            auto item = parseValue(depth + 1);
            if (!item)
                return std::nullopt;
            value.append(*item);
        }
        if (!take("]", 1))
            return std::nullopt;
        return value;
    }

    std::optional<EngineValue> parseNumber()
    {
        const int start = m_index;
        if (peek() == '+' || peek() == '-')
            ++m_index;
        while (peek() >= '0' && peek() <= '9')
            ++m_index;
        if (peek() == '.') {
            ++m_index;
            while (peek() >= '0' && peek() <= '9')
                ++m_index;
        }
        if (peek() == 'e' || peek() == 'E') {
            ++m_index;
            if (peek() == '+' || peek() == '-')
                ++m_index;
            while (peek() >= '0' && peek() <= '9')
                ++m_index;
        }
        if (m_index <= start)
            return std::nullopt;
        bool ok = false;
        const double number = m_bytes.mid(start, m_index - start).toDouble(&ok);
        if (!ok)
            return std::nullopt;
        return EngineValue::makeNumber(number);
    }

    std::optional<EngineValue> parseString()
    {
        if (!take("(", 1))
            return std::nullopt;
        QByteArray raw;
        while (!atEnd()) {
            const char byte = peek();
            ++m_index;
            if (byte == ')')
                break;
            if (byte == '\\') {
                if (atEnd())
                    return std::nullopt;
                const char escaped = peek();
                ++m_index;
                if (escaped == 'n')
                    raw.append('\n');
                else if (escaped == 'r')
                    raw.append('\r');
                else if (escaped == 't')
                    raw.append('\t');
                else if (escaped >= '0' && escaped <= '7') {
                    int value = escaped - '0';
                    for (int index = 0; index < 2; ++index) {
                        const char digit = peek();
                        if (digit < '0' || digit > '7')
                            break;
                        ++m_index;
                        value = value * 8 + (digit - '0');
                    }
                    raw.append(char(value & 0xFF));
                } else if (escaped != '\n' && escaped != '\r') {
                    raw.append(escaped);
                }
            } else {
                raw.append(byte);
            }
        }
        return EngineValue::makeString(decode(raw));
    }

    std::optional<EngineValue> parseHexString()
    {
        if (!take("<", 1))
            return std::nullopt;
        QVector<int> nibbles;
        while (!atEnd() && peek() != '>') {
            const char byte = peek();
            ++m_index;
            const int value = nibbleValue(byte);
            if (value >= 0)
                nibbles.push_back(value);
        }
        if (!take(">", 1))
            return std::nullopt;
        QByteArray raw;
        for (int index = 0; index + 1 < nibbles.size(); index += 2)
            raw.append(char((nibbles[index] << 4) | nibbles[index + 1]));
        return EngineValue::makeString(decode(raw));
    }

    static int nibbleValue(char byte)
    {
        if (byte >= '0' && byte <= '9')
            return byte - '0';
        if (byte >= 'a' && byte <= 'f')
            return byte - 'a' + 10;
        if (byte >= 'A' && byte <= 'F')
            return byte - 'A' + 10;
        return -1;
    }

    /// Engine strings are latin-1, unless they begin with a byte-order mark, in which case they are
    /// UTF-16 big endian.
    static QString decode(const QByteArray &raw)
    {
        if (raw.size() >= 2 && quint8(raw.at(0)) == 0xFE && quint8(raw.at(1)) == 0xFF) {
            const QByteArray body = raw.mid(2);
            return QStringDecoder(QStringDecoder::Utf16BE).decode(body);
        }
        return QString::fromLatin1(raw);
    }

    QString readToken()
    {
        const int start = m_index;
        while (!atEnd()) {
            const char byte = peek();
            if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r' || byte == '/' || byte == '>'
                || byte == ']' || byte == ')')
                break;
            ++m_index;
        }
        return QString::fromLatin1(m_bytes.mid(start, m_index - start));
    }

    const QByteArray &m_bytes;
    int m_index = 0;
};

} // namespace

EngineValue EngineValue::makeNumber(double number)
{
    EngineValue value;
    value.m_kind = Kind::Number;
    value.m_number = number;
    return value;
}

EngineValue EngineValue::makeBoolean(bool flag)
{
    EngineValue value;
    value.m_kind = Kind::Boolean;
    value.m_boolean = flag;
    return value;
}

EngineValue EngineValue::makeString(const QString &text)
{
    EngineValue value;
    value.m_kind = Kind::String;
    value.m_text = text;
    return value;
}

EngineValue EngineValue::makeDictionary()
{
    EngineValue value;
    value.m_kind = Kind::Dictionary;
    return value;
}

EngineValue EngineValue::makeArray()
{
    EngineValue value;
    value.m_kind = Kind::Array;
    return value;
}
const EngineValue *EngineValue::walk(std::initializer_list<const char *> keys) const
{
    const EngineValue *current = this;
    for (const char *key : keys) {
        if (!current || !current->isDictionary())
            return nullptr;
        const auto found = current->m_items.constFind(QString::fromLatin1(key));
        if (found == current->m_items.constEnd())
            return nullptr;
        current = &found.value();
    }
    return current;
}

std::optional<double> EngineValue::numberAt(std::initializer_list<const char *> keys) const
{
    const EngineValue *value = walk(keys);
    if (value && value->isNumber())
        return value->number();
    return std::nullopt;
}

std::optional<bool> EngineValue::booleanAt(std::initializer_list<const char *> keys) const
{
    const EngineValue *value = walk(keys);
    if (value && value->isBoolean())
        return value->boolean();
    return std::nullopt;
}

std::optional<QString> EngineValue::stringAt(std::initializer_list<const char *> keys) const
{
    const EngineValue *value = walk(keys);
    if (value && value->isString())
        return value->text();
    return std::nullopt;
}

const EngineValue *EngineValue::arrayAt(std::initializer_list<const char *> keys) const
{
    const EngineValue *value = walk(keys);
    return value && value->isArray() ? value : nullptr;
}

std::optional<EngineValue> parseEngineData(const QByteArray &bytes)
{
    EngineReader reader(bytes);
    reader.seek(0);
    if (auto value = reader.parseValue())
        return value;
    // The block's first bytes are a header: the dictionary itself begins at the first `<<`.
    const int start = bytes.indexOf("<<");
    if (start <= 0)
        return std::nullopt;
    reader.seek(start);
    return reader.parseValue();
}

} // namespace comp

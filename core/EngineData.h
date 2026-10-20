#pragma once
//
// Photoshop's text-engine dictionary: the `EngineData` block of a type layer, written in a small
// PostScript-like subset (`<< /Key value >>`, arrays, names, numbers, `(strings)`, hex strings and
// booleans). It is where a type layer's font, size, color, tracking, leading and alignment live.
//
// Only reading is needed: the value tree is walked by name to pull a run's style out of it.

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVector>

#include <initializer_list>
#include <optional>

namespace comp {

class EngineValue {
public:
    enum class Kind { Number, Boolean, String, Dictionary, Array };

    Kind kind() const { return m_kind; }
    double number() const { return m_number; }
    bool boolean() const { return m_boolean; }
    const QString &text() const { return m_text; }
    const QHash<QString, EngineValue> &items() const { return m_items; }
    const QVector<EngineValue> &elements() const { return m_elements; }

    bool isNumber() const { return m_kind == Kind::Number; }
    bool isBoolean() const { return m_kind == Kind::Boolean; }
    bool isString() const { return m_kind == Kind::String; }
    bool isDictionary() const { return m_kind == Kind::Dictionary; }
    bool isArray() const { return m_kind == Kind::Array; }

    /// Follows a path of dictionary keys, or nothing when any step is missing.
    const EngineValue *walk(std::initializer_list<const char *> keys) const;
    std::optional<double> numberAt(std::initializer_list<const char *> keys) const;
    std::optional<bool> booleanAt(std::initializer_list<const char *> keys) const;
    /// A string at the path, whether it was written as a name, a (string) or a hex string.
    std::optional<QString> stringAt(std::initializer_list<const char *> keys) const;
    const EngineValue *arrayAt(std::initializer_list<const char *> keys) const;

    /// The values the reader builds: one per kind, then the two ways to fill a container.
    static EngineValue makeNumber(double number);
    static EngineValue makeBoolean(bool flag);
    static EngineValue makeString(const QString &text);
    static EngineValue makeDictionary();
    static EngineValue makeArray();
    void insert(const QString &key, const EngineValue &value) { m_items.insert(key, value); }
    void append(const EngineValue &value) { m_elements.push_back(value); }

private:
    friend std::optional<EngineValue> parseEngineData(const QByteArray &);

    Kind m_kind = Kind::Number;
    double m_number = 0;
    bool m_boolean = false;
    QString m_text;
    QHash<QString, EngineValue> m_items;
    QVector<EngineValue> m_elements;
};

/// Reads the dictionary an `EngineData` block holds. The block may begin with a few bytes before the
/// opening `<<`, so the first one is looked for.
std::optional<EngineValue> parseEngineData(const QByteArray &bytes);

} // namespace comp

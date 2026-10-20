/// The one place an interface string is looked up.
///
/// Every label, menu title, button and message goes through `ui::text`, which is Qt's own
/// translation call with a single context. Keeping it to one context means the translation file has
/// one section rather than one per class, which suits a program whose interface is built in a
/// handful of files.
///
/// Strings that are not in the translation file come back unchanged, so an untranslated label shows
/// its English source rather than an empty box.

#ifndef COMP_UI_H
#define COMP_UI_H

#include <QCoreApplication>
#include <QString>

namespace ui {

/// Translates `source` for display. The source text is the key, as Qt expects.
inline QString text(const char *source)
{
    return QCoreApplication::translate("Compositor", source);
}

} // namespace ui

#endif

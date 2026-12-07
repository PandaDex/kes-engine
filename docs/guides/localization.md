---
title: Localization
description: Key-based translations in .po files, used from C++ and UI documents.
sidebar:
  order: 14
---

Text is looked up by key, such as `#MainMenu.NewGame`. Translations are standard GNU gettext `.po` files, one per language, so any PO editor (Poedit, Weblate, Crowdin, Lokalize) works on them.

## Files

```
content/localization/
    en.po       source language: text for every key
    pl.po
    pt_BR.po
```

The file name is the language code, case-insensitive (`pt-BR.po` works too). Files must be UTF-8.

`msgid` is the key and `msgstr` the text in that file's language. Every language, English included, has its own file with the same keys:

```po
# en.po
msgid "MainMenu.NewGame"
msgstr "New Game"

msgid "Inventory.Apples"
msgid_plural "Inventory.Apples"
msgstr[0] "{0} apple"
msgstr[1] "{0} apples"
```

```po
# pl.po
msgid "MainMenu.NewGame"
msgstr "Nowa gra"

msgid "Inventory.Apples"
msgid_plural "Inventory.Apples"
msgstr[0] "{0} jabłko"
msgstr[1] "{0} jabłka"
msgstr[2] "{0} jabłek"
```

A plural entry repeats the key in `msgid_plural`, because PO tools reject `msgstr[n]` without it. Plural rules come from the file header's `Plural-Forms`.

- Keys start with a letter, then letters, digits, `.`, `_` or `-`.
- `#, fuzzy` entries and empty `msgstr` count as untranslated.
- Entries with `msgctxt` are ignored and logged.
- A file with a parse error is logged with its line and that language isn't used.

## Lookup

`Tr("#MainMenu.NewGame")` returns the first of:

1. the text in the active language
2. the text in the source language (`en` unless changed)
3. `#MainMenu.NewGame` itself, logged once per language

So a missing translation shows English, and a key with no English text stands out on screen.

## In C++

```cpp
#include "localization.h"

Tr("#MainMenu.NewGame");                         // the '#' is optional here
TrPlural("#Inventory.Apples", count);
LocFormat(TrPlural("#Inventory.Apples", count), { std::to_string(count) });
LocFormat(Tr("#Combat.Kill"), { killer, victim });   // "{0} killed {1}"; translators may reorder
```

Results are copies, valid after a language change. Lookups are main-thread only.

Text you built with `Tr()` and stored won't change when the language does. Rebuild it in `app.onLanguageChanged`, or compare `LocalizationGetGeneration()` with the value you last saw.

## In UI documents

A text node, `<title>` or `<textarea>` whose whole content is a key is replaced by its translation when the document loads:

```html
<head><title>#MainMenu.Title</title></head>
<button onclick="new_game">#MainMenu.NewGame</button>
```

- Other text is left alone, so `<p>#1 Player</p>` isn't touched.
- One key per text node. `Press <b>#Input.Start</b>` works because the `<b>` content is its own node. Prefer one key per sentence.
- Data bindings work inside translations: `Score: {{score}}` in `en.po`, `Wynik: {{score}}` in `pl.po`.
- Attribute values (`placeholder`, `value`) aren't translated. Set them from C++ with `Tr()`.

When the language changes, the engine reloads every document loaded from a file, then calls `app.onLanguageChanged`. `Rml::ElementDocument*` pointers from before are invalid at that point. Data models live on the context and survive. Documents from `LoadDocumentFromMemory` aren't reloaded; rebuild them in the callback.

## Choosing the language

The language is a [game setting](settings.md):

```ini
[GameSettings]
Language=auto
```

`auto` takes the first OS language that has a `.po` file, else the source language. A region falls back to its base language: `pl_PL` uses `pl.po` when there's no `pl_PL.po`. `-language=pl` on the command line overrides the setting for one run.

A language menu:

```cpp
for (const std::string& code : LocalizationGetAvailableLanguages())   // "en", "de", "pl", ...
    AddLanguageOption(code);

GameSettings* settings = GetGameSettings();
settings->SetLanguage("pl");
settings->ApplySettings(false);   // loads pl.po, reloads UI documents, saves
```

To use a source language other than English, call `LocalizationSetSourceLanguage("pl")` before `EngineStart`.

In debug builds **F7** re-reads the `.po` files.

## Editor

The Localization tab (**Window > Localization**, or open any `.po`) edits every language of the project at once.

- **Table**: one row per key, one column per language. Pick and reorder the columns; the choice is remembered per project. Untranslated cells are red, fuzzy ones yellow, and each header shows how much of that language is done.
- **Details**: every visible language for the selected key, with all plural forms, the fuzzy flag, a translator note and where the key is used. Renaming a key renames it in every file. Changing the source text marks translations fuzzy.
- **Filters**: search keys and text, show only keys that need work, untranslated, fuzzy, or unused in the project. F3 jumps to the next key that needs work.
- **Missing keys**: the editor scans the project folder for `Tr("#Key")`, `TrPlural` and `LocalizationHasKey` calls in C++, `#Key` text nodes in `.rml`, and `#Some.Key` in other text files. Keys no `.po` defines are listed with file and line, and can be added from there.
- **Project > Add Language** creates `<code>.po` with every key and the right `Plural-Forms` for common languages.

Saving writes only changed files and keeps comments, references and obsolete entries. Each file is checked with the engine's own parser first, so the editor never writes a file the game would reject. Everything can be undone.

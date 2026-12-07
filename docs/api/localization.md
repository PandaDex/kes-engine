---
title: Localization
description: Translation lookups, plurals, formatting and language selection.
sidebar:
  order: 15
---

```cpp
#include "localization.h"
```

Main thread only. See the [Localization guide](../guides/localization.md).

## Lookup

| Function | |
| --- | --- |
| `std::string Tr(std::string_view key)` | translation, or the source language's text, or the key itself |
| `std::string TrPlural(std::string_view key, uint64_t n)` | plural form for `n` |
| `std::string LocFormat(std::string_view pattern, std::initializer_list<std::string_view> args)` | replaces `{0}`, `{1}`, ... Other braces are left alone. |
| `bool LocalizationHasKey(std::string_view key)` | |

Keys may be passed with or without the leading `#`.

## Languages

| Function | |
| --- | --- |
| `bool LocalizationSetLanguage(std::string_view language)` | a code or `"auto"`. Prefer `GameSettings::SetLanguage`, which also saves and reloads UI. |
| `const std::string& LocalizationGetLanguage()` | the language in use |
| `const std::string& LocalizationGetRequestedLanguage()` | what was asked for, possibly `"auto"` |
| `std::vector<std::string> LocalizationGetAvailableLanguages()` | codes with a `.po` file |
| `void LocalizationSetSourceLanguage(std::string_view)` | fallback language, `en` by default. Call before `EngineStart`. |
| `const std::string& LocalizationGetSourceLanguage()` | |
| `uint64_t LocalizationGetGeneration()` | changes on every language change or reload |
| `std::string LocalizationNormalizeLanguageCode(std::string_view)` | `"pt-br"` → `"pt_BR"` |
| `void LocalizationReload()` | re-read the `.po` files |

`kLocalizationDirectory` is `"localization"`, relative to the content root.

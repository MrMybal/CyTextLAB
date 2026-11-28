---
id: library
title: Bibliothèque C++20
description: Intégrer le moteur et retrouver les API publiques.
section: Intégrations
order: 4
sourceRevision: 1
previous: mcp#connect
next:
---

## Intégrer le moteur {#embed}

Liez `CyTextLab::CyTextLab` et incluez `<cytextlab/cytextlab.hpp>`. Créez un `Document` depuis du texte ou un fichier. Les octets d’origine et leur empreinte SHA-256 restent accessibles. Le lecteur natif accepte UTF-8, UTF-8 avec marque d’ordre des octets et UTF-16 avec cette marque.

```cpp
#include <cytextlab/cytextlab.hpp>

auto document = cytextlab::Document::from_text("Le musée ouvre mardi.", {"fr"});
auto summary = cytextlab::statistics(document);
auto json = cytextlab::report_json(document);
```

## Trouver une API {#api}

| Tâche | API publiques |
| --- | --- |
| Compter et explorer les termes | `statistics`, `frequencies`, `ngrams`, `concordance`, `collocates` |
| Comparer des textes | `diff`, `shared_passages`, `style_profile`, `style_distance`, `burrows_delta` |
| Examiner ou exporter | `inspect_unicode`, `sha256`, `report_json`, `frequencies_csv` |
| Gérer les outils d’analyse | `ToolRegistry`, `ToolInfo`, ABI des plugins Windows |

Un `Span` est un intervalle semi-ouvert en octets dans le texte extrait en UTF-8. Utilisez l’API du document pour retrouver le passage correspondant. La cible facultative `CyTextLab::UI` fournit un panneau CyUI pour une application ImGui existante.

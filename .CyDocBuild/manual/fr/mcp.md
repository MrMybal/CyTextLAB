---
id: mcp
title: Connecter un client MCP
description: Découvrir les outils, filtrer les résultats et analyser un texte avec un client MCP local.
section: Intégrations
order: 3
sourceRevision: 3
previous:
next: library#embed
---

## Se connecter sur stdio {#connect}

Configurez le client pour lancer `bin/CyTextLabNativeMCP.exe` sous Windows
ou `bin/CyTextLabNativeMCP` sous Linux avec `--stdio`. Indiquez le chemin absolu de l’exécutable.

Utilisez `cy_tools_search` avec `view:"categories"` pour parcourir l’API,
ou avec `view:"documentation"` pour trouver le guide IA et le manuel.
Chargez le schéma avec `cy_tools_describe` et appelez l’outil via `cy_tools_call`.
Code Mode est accessible via `cy_tools_execute`. Les arguments `--no-code-mode`
et `--no-documentation` désactivent ces options.

## Soumettre et lire une analyse {#jobs}

Appelez `text.analyze` via `cy_tools_call`.

```json
{"name":"text.analyze","arguments":{"text":"Le musée ouvre mardi.","locale":"fr"}}
```

Pour filtrer un résultat volumineux, passez `grep` à `cy_tools_call`. Continuez
la recherche avec `cy_resources_grep` en utilisant l’URI du résultat conservé
et le curseur retourné.

Le compagnon CyToolsCore sous Windows, `CyTextLabMCP.exe`, reste disponible
pour les intégrations par tâches qui utilisent `op_cytextlab_analyze` et `cy_get_job`.

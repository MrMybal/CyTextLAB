---
id: mcp
title: Connecter un client MCP
description: Lancer le compagnon MCP local et lire les résultats d’une tâche d’analyse.
section: Intégrations
order: 3
sourceRevision: 2
previous:
next: library#embed
---

## Se connecter sur stdio {#connect}

Le compagnon MCP fourni est disponible sous Windows.

Configurez le client pour lancer l’exécutable installé `bin/CyTextLabMCP.exe` avec l’argument `--stdio`. Indiquez son chemin absolu sur votre machine. Utilisez `tools/list` pour découvrir les outils disponibles.

## Soumettre et lire une analyse {#jobs}

Appelez `op_cytextlab_analyze` avec un objet `parameters`.

```json
{"parameters":{"text":"Le musée ouvre mardi.","locale":"fr"}}
```

Récupérez le `jobId` retourné et interrogez `cy_get_job` jusqu’à la fin de la tâche. Avec l’état `Completed`, lisez `outputs`. En cas d’échec, consultez l’erreur de la tâche.

Utilisez `op_cytextlab_compare` pour obtenir la distance stylistique et les passages communs. `op_cytextlab_list_tools` répertorie les identifiants natifs acceptés par `op_cytextlab_run_tool`. Le compagnon s’appuie sur CyToolsCore pour gérer les tâches et les sessions temporaires.

# Serveur MCP natif CyTextLab

Le serveur `CyTextLabNativeMCP` utilise CyMCPSDK 0.8.0. Il fournit l’analyse,
la comparaison et les outils natifs de CyTextLab sur stdio sous Windows et
Linux. Le compagnon Windows `CyTextLabMCP.exe` conserve ses commandes CyToolsCore,
ses tâches, ses réglages de stockage et sa gestion des modèles.

## Compiler

```sh
cmake -S . -B out/mcp -DCYTEXTLAB_BUILD_MCP=ON -DCYTEXTLAB_CYMCPSDK_SOURCE_DIR=/path/to/CyMCPSDK
cmake --build out/mcp --parallel
ctest --test-dir out/mcp --parallel 4 --output-on-failure
```

Le SDK se compile avec CMake 3.24 ou plus récent. Pour utiliser un SDK installé,
omettre `CYTEXTLAB_CYMCPSDK_SOURCE_DIR` et ajouter son préfixe à `CMAKE_PREFIX_PATH`.
Le SDK installé doit fournir `CyMCP::MCP` pour le serveur de bureau.

- `CYMCP_BUILD_CODE_MODE=ON` compile le moteur embarqué et expose
  `cy_tools_execute` par défaut. En hors ligne, passer `CYMCP_QUICKJS_SOURCE_DIR`
  au SDK source. `--no-code-mode` démarre le serveur avec le gateway standard.
- `CYMCP_ENABLE_INSIGHT=ON` sélectionne le runtime partagé CyInsightLib 0.1.1
  fourni par le SDK. Définir `CYMCP_TRACE_FILE` pour que le serveur ouvre une
  capture. Les portées statiques excluent les arguments, résultats, scripts et
  liens. La capture se termine à l’arrêt du serveur.
- Sur Android, intégrer la cible `CyTextLab::Gateway` dans le processus hôte.
  Fournir ICU pour la cible Android, un registre CyTextLab et les politiques
  d’appel et de lecture de l’hôte à `make_mcp_gateway`. Le serveur stdio de
  bureau n’est pas construit sur Android.
- `--plugins DIR` charge les plugins du dossier choisi par l’hôte. Le serveur
  compilé avec l’application Windows utilise par défaut le dossier `plugins`
  voisin et prend en charge `--model-cache DIR` pour les détecteurs compilés.

## Connexion et appels

Configurer le CLI comme client MCP natif avec le chemin absolu de
`CyTextLabNativeMCP` et l’argument `--stdio`. Les schémas initiaux couvrent les
cinq outils du gateway, ou six avec Code Mode. La catégorie `text` contient
`text.analyze` et `text.compare`. La catégorie `native` contient
`native.list_tools` et `native.run_tool`. Les opérations d’analyse gardent les
schémas de CyToolsCore. La limite de concurrence de l’analyse est d’un appel
natif à la fois, avec annulation coopérative avant et après le calcul.

Exemple pour un client qui utilise `mcpServers` dans sa configuration JSON.

```json
{
  "mcpServers": {
    "cytextlab": {
      "command": "D:/CyTextLab/bin/CyTextLabNativeMCP.exe",
      "args": ["--stdio", "--documentation-index", "D:/CyTextLab/mcp-documentation.json"]
    }
  }
}
```

```json
{"name":"cy_tools_search","arguments":{"view":"categories"}}
{"name":"cy_tools_search","arguments":{"category":"text","query":"Unicode"}}
{"name":"cy_tools_describe","arguments":{"name":"text.analyze"}}
{"name":"cy_tools_call","arguments":{"name":"text.analyze","arguments":{"text":"Le musée ouvre mardi."},"grep":{"text":"count","context_lines":1,"limit":1}}}
```

Pour lire la page suivante, appeler `cy_resources_grep` avec les mêmes options
de recherche, `uri: resource.uri` et `cursor: nextCursor`. Le SDK conserve le
résultat en mémoire avec un TTL et l’isole dans la session MCP du processus.
Le grep est littéral et le contexte est exprimé en lignes.

Exemple de corps pour `cy_tools_execute`, avec `input.text` et `input.other`
fournis dans l’appel MCP.

```javascript
const report = await tools.call('text.analyze', {text: input.text});
const comparison = await tools.call('text.compare', {left: input.text, right: input.other});
return {statistics: report.statistics, distance: comparison.style_distance};
```

## Index documentaire

L’index intégré référence le guide IA et le manuel CyDoc livré avec
l’application. Pour le personnaliser, copier [l’exemple d’index](mcp-documentation.example.json)
et démarrer le serveur avec `--documentation-index CHEMIN`. Une liste vide
ou `--no-documentation` désactive la vue. L’index accepte aussi les formats
`html`, `pdf`, `openapi` et les étiquettes personnalisées.

Chercher les entrées avec `cy_tools_search` et `{"view":"documentation"}`.
Le guide IA intégré est une ressource MCP autorisée que l’agent peut lire à la
demande via `cy_resources_read`. Le manuel CyDoc s’ouvre dans le lecteur à
l’URI indiquée. Les liens externes décrivent des documents à ouvrir côté client.

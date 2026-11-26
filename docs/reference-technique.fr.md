# Référence technique et évaluations de CyTextLab

[Retour au README](../README.fr.md)

CyTextLab est une bibliothèque **C++20** d’analyse de texte et de comparaison de documents. Le cœur fonctionne localement. Les analyseurs linguistiques et les détecteurs IA utilisent des modèles fournis par l’application hôte.

## Compiler et intégrer

Le cœur demande CMake 3.21 et les composants `uc` et `i18n` d’ICU4C 67 ou ultérieur. Sur Windows, ouvrir un terminal de développement C++ et ajouter les DLL d’ICU au `PATH` si la distribution les fournit séparément. La variable CMake `ICU_ROOT` indique le répertoire d’ICU quand CMake ne le trouve pas automatiquement.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix /chemin/installation
```

Dans l’application consommatrice, ajouter le préfixe d’installation à `CMAKE_PREFIX_PATH`.

```cmake
find_package(CyTextLab CONFIG REQUIRED)
target_link_libraries(MonApplication PRIVATE CyTextLab::CyTextLab)
```

Le même nom de cible est disponible avec `add_subdirectory(CyTextLab)`. Pour une bibliothèque statique, l’application et ses dépendances doivent utiliser des chaînes de compilation compatibles.

```cpp
#include <cytextlab/cytextlab.hpp>
#include <iostream>

int main() {
    using namespace cytextlab;
    const auto doc = Document::from_text(
        "# Rapport\n\nLa première version est archivée.\n"
        "La seconde version est disponible.", {"fr", TextFormat::markdown});

    for (const auto& hit : concordance(doc, "version")) {
        std::cout << doc.view(hit.left) << '[' << doc.view(hit.match) << ']'
                  << doc.view(hit.right) << '\n';
    }
    std::cout << report_json(doc);
}
```

## Interface intégrable et application Windows

| Intégration | Point d’entrée |
| --- | --- |
| Bibliothèque C++20 | `CyTextLab::CyTextLab` |
| Bibliothèque avec panneau CyUI | `CYTEXTLAB_BUILD_UI=ON`, puis `CyTextLab::UI` |
| Application autonome avec MCP | `CYTEXTLAB_BUILD_APP=ON`, puis installation du build |

Le panneau `cytextlab::ui::Workspace` affiche l’éditeur, les statistiques, les fréquences, la structure, les observations Unicode et les outils enregistrés. L’hôte fournit son contexte ImGui, son `ToolRegistry` et, s’il le souhaite, les actions d’ouverture et d’export. On peut aussi ajouter `ui/` directement à un projet qui a importé `CyTextLab::CyTextLab`. `ui/` utilise la cible `CyUI::Core` de l’hôte si elle existe, ou le code source indiqué par `CYTEXTLAB_CYUI_SOURCE_DIR`.

```cpp
#include <cytextlab/ui.hpp>

// À l’initialisation du contexte CyUI
cytextlab::ui::register_translations();
cytextlab::ToolRegistry outils;
cytextlab::ui::Workspace panneau(outils);

// Dans la fenêtre ImGui hôte, à chaque image
panneau.draw();
```

Pour l’application Windows x64, utiliser CMake 3.24 ou plus récent et un terminal de développement C++. Préparer le runtime privé avec le wheel Windows de CyToolsCore 0.14.0 et une distribution Python embarquable x64. Le paquet a été validé avec CPython 3.13.9. `--wheel-dir` permet d’utiliser un dossier local contenant les wheels des dépendances. [Sources et licences](../LICENCES/SOURCES.txt)

```powershell
python app/cytools/prepare_runtime.py `
  --python-embed ./deps/python-3.13.9-embed-amd64.zip `
  --wheel ./deps/CyToolsCore/dist/cytools_core-0.14.0-py3-none-win_amd64.whl `
  --output out/cytools-runtime
```

Si les DLL des dépendances sont ailleurs, renseigner `CYTEXTLAB_RUNTIME_DIRS` avec leurs dossiers. L’installation place les exécutables dans `bin/`, le runtime privé dans `bin/cytools/runtime/`, le plugin de lisibilité dans `bin/plugins/` et les notices dans `LICENCES/`. Le paquet utilise le runtime Visual C++ de la machine.

```powershell
cmake -S . -B build -DCYTEXTLAB_BUILD_APP=ON `
  -DCYTEXTLAB_CYUI_SOURCE_DIR=./deps/CyUI `
  -DCYTEXTLAB_CYTOOLS_RUNTIME_DIR="$PWD/out/cytools-runtime" `
  -DICU_ROOT=./deps/icu
cmake --build build --config Release
cmake --install build --config Release --prefix out/standalone-cytoolscore
```

`CyTextLab.exe` ouvre le bureau d’analyse en anglais ou en français. On peut coller du texte, ouvrir un fichier texte ou Markdown, explorer les résultats et exporter un rapport JSON. `CyTextLabMCP.exe` lance le runtime officiel CyToolsCore et son transport natif inclus. Le [manifeste CyTool](../app/cytools/CyTool.json) décrit les opérations et leurs schémas. Le même moteur C++ fournit les analyses à l’interface et au compagnon.

Le [dossier de documents de test](../documents-test/README.md) fournit des paires de textes humains et générés en français et des exemples de chiffrement classique avec corrigé.

Pour un client IA qui utilise le champ `mcpServers`, indiquer le chemin absolu de l’exécutable installé.

```json
{
  "mcpServers": {
    "cytextlab": {
      "command": "C:/Applications/CyTextLab/bin/CyTextLabMCP.exe",
      "args": ["--stdio"]
    }
  }
}
```

Les identifiants restent `cytextlab_analyze`, `cytextlab_compare`, `cytextlab_list_tools` et `cytextlab_run_tool`. En MCP, CyToolsCore ajoute le préfixe `op_` et attend les arguments dans `parameters`. Par exemple, appeler `op_cytextlab_run_tool` avec `{"parameters":{"text":"Bonjour le monde.","tool":"readability.fr.lix"}}`. L’appel renvoie un `jobId`. Consulter `cy_get_job` jusqu’à l’état `Completed`, puis lire `outputs`. Les résultats incluent le rapport, la distance de style et les passages communs, ou le JSON de l’outil sélectionné.

`CyTextLabMCP.exe describe` décrit le Tool en CLI. `CyTextLabMCP.exe --data-dir CHEMIN serve --port 8766` démarre explicitement le service local sur `127.0.0.1`. Le mode stdio utilise un dossier temporaire privé sans `--data-dir` explicite. Le dossier de plugins par défaut est `bin/plugins/`. `--plugins DIR` permet de choisir un dossier de confiance.

## Distribuer CyTextLab avec CyInstaller

Le setup Windows x64 installe CyTextLab pour l’utilisateur courant. Il inclut l’interface, les DLL, le plugin de lisibilité, le compagnon MCP et le moteur CyInstaller. Les poids des détecteurs restent dans `data/models/`, à télécharger depuis CyTextLab. Le setup hors ligne contient le programme complet. Si le redistribuable Visual C++ x64 est absent, son installation peut demander une connexion réseau et une élévation.

Préparer une release depuis un build Windows Release avec la version d’application déclarée dans `CYTEXTLAB_DESKTOP_VERSION` et une entrée correspondante dans [CHANGELOG.md](../CHANGELOG.md). Utiliser le moteur CyInstaller de confiance, avec son interface et les notices du même jeu de sources. La clé privée doit rester hors du dépôt et correspondre à la clé publique de [.cyinstaller/cyinstaller.json](../.cyinstaller/cyinstaller.json).

```powershell
python .cyinstaller/package.py `
  --build-dir out/build-cyinstaller `
  --engine D:/_Project/CyInstaller/build/bin/Release/cyinstall.exe `
  --key "$env:LOCALAPPDATA/CyInstaller/Signing/CyTextLab/publisher.key" `
  --output out/cyinstaller/0.1.0
```

Pour la version suivante, passer aussi `--previous` avec le fichier `update.json` de la version précédente. Le script prépare une installation CMake vierge et demande à CyInstaller de produire les fichiers de release signés. La bibliothèque C++ reste en version 0.1.0.

Le dépôt de sources privé permet de distribuer le setup hors ligne. Pour activer les mises à jour dans **Aide → Rechercher des mises à jour…**, préparer la release avec `--distribution ORGANISATION/DÉPÔT` et publier les fichiers générés dans ce dépôt accessible sans authentification. Les utilisateurs d’un setup hors ligne passent à ce canal avec le setup d’une version plus récente. CyInstaller consulte alors le canal stable. Il propose le retour arrière si la nouvelle version échoue plusieurs fois avant de confirmer son démarrage.

Une première installation nécessite un dossier vide. Pour passer d’une copie portable à une installation gérée, utiliser un autre dossier et recopier les modèles de `data/models/` ainsi que les préférences de `data/settings/`. Garder les dossiers d’enquête et leurs pièces à leur emplacement habituel. En cas d’installation endommagée, utiliser le setup de confiance de la même version ou d’une version plus récente. La désinstallation standard conserve les modèles et les préférences locaux. Avant une désinstallation avec nettoyage, sauvegarder `data/`, qui se trouve dans la racine d’installation.

### Installer les détecteurs IA

Dans l’application, ouvrir **Modèles**, puis cliquer sur **Télécharger ou reprendre** pour ALMAnaCH ou DetectRL-X. Le panneau indique le dossier d’installation, la licence, la source et la taille de chaque modèle, environ 1,12 Go. Le téléchargement se fait en arrière-plan et peut être mis en pause. Le modèle devient disponible après vérification de la taille et du SHA-256 de ses fichiers.

Les poids et le tokenizer s’installent par défaut dans **`data/models/` à la racine de CyTextLab**. Le paquet de distribution crée ce dossier pour les installations à la demande. Les deux exécutables acceptent `--model-cache DIR` pour réutiliser ponctuellement un dossier de modèles existant. CyToolsCore détecte les installations complètes au démarrage de son runtime et les référence sur place si le service externe CyModelHub est disponible.

Dans **Options → Stockage de l’installation**, choisir le cache de téléchargement **Local à CyTextLab** ou **Dossier partagé**, puis enregistrer et relancer l’application. CyToolsCore utilise `runtime/download-cache/` en mode local et le sous-dossier `downloads/` du dossier commun en mode partagé. Les téléchargements partiels restent dans le cache choisi pour permettre la reprise. Le changement de cache conserve les installations existantes dans leur dossier. La préférence du Tool se trouve dans `data/settings/installation-storage.json`.

Une compilation avec `CYTEXTLAB_WITH_XLMR=ON` active les outils `ai.almanach` et `ai.detectrl_x`. Avec `CYTEXTLAB_WITH_CURL=ON`, l’installation est accessible depuis la fenêtre et depuis la ligne de commande.

Si le réseau fournit sa propre autorité TLS, les deux exécutables acceptent `--ca-bundle FICHIER.pem` pour les téléchargements.

```powershell
./CyTextLabMCP.exe --install-model almanach
./CyTextLabMCP.exe --install-model detectrl-x
```

Pour distribuer un paquet avec ces options, conserver les notices fournies dans les distributions indiquées par `ONNXRuntime_ROOT` et `CURL_ROOT`. Indiquer le dossier source de SentencePiece via `CYTEXTLAB_SENTENCEPIECE_SOURCE_DIR` pour installer ses notices avec le paquet.

## API d’analyse

| Domaine | API |
| --- | --- |
| Original et structure | `Document`, `SourceInfo`, `TextExtractor`, `topic_segments` |
| Statistiques et corpus | `statistics`, `frequencies`, `ngrams`, `concordance`, `collocates`, `keyness` |
| Comparaison | `diff`, `shared_passages`, `style_profile`, `style_distance`, `burrows_delta`, `style_changes` |
| Unicode | `inspect_unicode`, `unicode_version`, `sha256`, `sha256_file` |
| Linguistique | `LinguisticAnalyzer`, `import_conllu`, `lemma_frequencies`, `UdpipeAnalyzer` |
| Modèles | `ModelStore`, `AiDetector`, `LinearAiDetector`, `OnnxAiDetector` |
| Exports | `report_json`, `frequencies_csv` |
| Extensions | `ToolRegistry`, `ToolInfo`, ABI C des plugins Windows |

- Les `Span` désignent des intervalles semi-ouverts en **octets UTF-8 dans le texte extrait**. `Document::original_bytes()` restitue les octets fournis à l’import. `SourceInfo` conserve entre autres leur empreinte et les repères fournis par l’extracteur. L’import natif accepte UTF-8, UTF-8 avec BOM et UTF-16 avec BOM. `TextExtractor` permet à l’hôte de raccorder un extracteur DOCX, PDF ou OCR.
- ICU segmente les mots, phrases et graphèmes. Les fréquences usuelles regroupent la casse, les équivalents canoniques NFC et les variantes usuelles de l’apostrophe. Les nombres font partie des unités comptées. Les exclusions filtrent les résultats sans réduire le dénominateur. Pour les n-grammes, le dénominateur est le nombre de fenêtres possibles. MATTR est absent lorsque le document est plus court que la fenêtre demandée.
- Le plan Markdown reconnaît les titres ATX, citations, éléments de liste et blocs de code délimités. Les mesures lexicales portent sur le texte extrait fourni, y compris le contenu des blocs. La segmentation thématique propose des frontières à partir des variations de vocabulaire entre blocs.
- `diff` compare les octets par ligne ou unité lexicale, séparateurs compris. Si le budget de calcul est atteint, `exact` vaut `false` et les deux textes restent entièrement représentés. `shared_passages` compare les suites d’unités normalisées et signale une recherche incomplète via `truncated`.
- `import_conllu` lit les annotations CoNLL-U qui portent des `TokenRange`. Les éléments syntaxiques d’une contraction peuvent partager l’intervalle de la forme originale. Les indices `head` pointent dans `LinguisticAnalysis::tokens`. Les fournisseurs qui produisent des entités peuvent les restituer via `LinguisticAnalysis::entities`.
- `report_json` inclut les versions du moteur, l’empreinte, les paramètres et les résultats. `ReportOptions::include_text` ajoute intégralement le texte extrait. Les termes du tableau de fréquences font partie du rapport dans les deux cas.

## Ajouter des outils et des plugins

`ToolRegistry::add` enregistre une fonction C++ qui reçoit un `Document` et ses options JSON. `tools()` liste les outils par identifiant et `run()` exécute un outil par identifiant. Les identifiants sont uniques et sensibles à la casse. Chaque outil définit le schéma de ses options et de son résultat JSON.

Sous Windows, `load_plugins(dossier)` charge les DLL à la racine du dossier dans l’ordre des noms et retourne l’état de chaque fichier. Une DLL incompatible ou un identifiant en conflit produit un diagnostic pour ce fichier. Les outils d’une même DLL sont enregistrés ensemble et un nouveau scan du même dossier conserve les outils déjà chargés. Les DLL restent chargées pendant la durée de vie du registre.

```cpp
#include <cytextlab/cytextlab.hpp>
#include <iostream>

int main() {
    cytextlab::ToolRegistry registry;
    for (const auto& plugin : registry.load_plugins("plugins")) {
        if (plugin.status == cytextlab::PluginLoadStatus::failed) {
            std::cerr << plugin.path << ' ' << plugin.error << '\n';
        }
    }
    const auto document = cytextlab::Document::from_text("été");
    std::cout << registry.run("sample.utf8-bytes", document) << '\n';
}
```

Pour compiler une DLL, inclure `cytextlab/plugin.h` et exporter `cytextlab_plugin_v1` avec liaison C et la signature `CyTextLabEntryV1`. La DLL fournit ses métadonnées et ses outils à travers un descripteur de version 1. Chaque outil reçoit le texte extrait, la locale et les options JSON sous forme de vues UTF-8. Il écrit son résultat par la fonction de rappel de l’hôte. Un retour non nul signale une erreur et permet de transmettre un message. Les appels peuvent être concurrents et les vues ne sont valides que pendant l’appel. La DLL doit avoir la même architecture que l’application. Elle peut être compilée séparément à partir du seul en-tête C.

Le plugin d’exemple se trouve dans `tests/sample_plugin.cpp`. Avec les tests CMake activés, la cible `cytextlab-test-plugin` produit la DLL utilisée par CTest. Le compteur renvoie `{"utf8_bytes":5}` sur `été` et le deuxième outil restitue ses options JSON. Les DLL s’exécutent avec les droits du processus hôte. Le dossier de chargement doit donc contenir du code de confiance. Windows recherche les dépendances dans le dossier de la DLL et dans les répertoires système selon les règles de `LoadLibraryExW`. [Documentation Microsoft](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryexw)

### Plugin de lisibilité du français

Sur Windows, `CYTEXTLAB_BUILD_PLUGINS` construit `cytextlab-readability-fr.dll`. L’option est activée par défaut lorsque CyTextLab est compilé comme projet principal. Le dossier de sortie est `build/plugins` avec Ninja, ou `build/plugins/<configuration>` avec un générateur multiconfiguration. L’installation place la DLL dans `lib/cytextlab/plugins` par défaut.

```cpp
cytextlab::ToolRegistry registry;
const auto plugins = registry.load_plugins("build/plugins");
const auto texte = cytextlab::Document::from_text("Un chat dort. Le soleil se lève.", {"fr"});
const auto json = registry.run("readability.fr", texte);
```

L’outil applique l’indice de Kandel–Moles au texte extrait. Le score brut vaut `207 − 1,015 × mots par phrase − 73,6 × syllabes par mot` et peut dépasser 100 ou descendre sous 0. Un score plus élevé indique une lecture estimée plus facile. Le JSON restitue le score, les comptes et les deux moyennes. [Application de la formule à la simplification du français](https://aclanthology.org/2020.jeptalnrecital-taln.33.pdf)

ICU segmente le texte en mots et phrases. Le plugin exclut les tokens numériques et compte les phrases contenant au moins un mot. Il estime les syllabes à partir des groupes de voyelles, du `e` ou `es` final et de certains hiatus. Les sigles et les terminaisons ambiguës comme `-ent` peuvent rendre cette estimation moins précise. L’outil utilise la locale du document, accepte les variantes de `fr` et ne requiert aucun poids de modèle. Une entrée sans mots ou déclarée dans une autre langue donne `score: null` avec le motif `no_words` ou `unsupported_locale`.

Les tests chargent la DLL et comparent trois paires écrites pour le test. Les versions simples obtiennent respectivement 127,31, 91,19 et 106,00, contre 30,77, 13,59 et 6,62 pour les versions complexes. Le test CTest `cytextlab-readability-fr` vérifie aussi un exemple calculable à la main, les accents et l’élision, ainsi que les entrées sans score.

#### Évaluation sur des corpus français publiés

Le premier essai utilise `ToolRegistry` et la DLL `readability.fr` 1.0.0. Le corpus CLEAR–Cochrane apparie les résumés complets pour spécialistes et grand public par identifiant de revue. L’archive contient 3 814 paires complètes, 45 résumés pour spécialistes seuls et 3 résumés grand public seuls. Le sous-ensemble ALECTOR publié par CATIE-AQ fournit 1 108 paires de segments issus de textes simplifiés manuellement. Chaque paire complète compte une fois et tous les textes appariés ont reçu un score. [CLEAR–Cochrane, Université de Lille](https://clear.univ-lille.fr/ressources), [article ALECTOR](https://aclanthology.org/2020.lrec-1.169/), [données CATIE-AQ](https://huggingface.co/datasets/CATIE-AQ/frenchSIMPLIFICATION/tree/dc498b3aa0bb14a1b36c9507b7867647300a06d8)

| Corpus | Paires | Score plus élevé après simplification | Score égal | Score plus bas | Gain moyen | Gain médian |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| CLEAR–Cochrane, résumés | 3 814 | 2 246 (58,9 %) | 0 | 1 568 | +1,41 | +1,44 |
| ALECTOR via CATIE-AQ, segments | 1 108 | 761 (68,7 %) | 107 | 240 | +7,27 | +5,81 |

Sur CLEAR–Cochrane, le score moyen passe de 47,39 à 48,80. La moyenne par texte des syllabes estimées par mot descend de 1,893 à 1,850, tandis que celle des mots par phrase passe de 19,99 à 21,70. Dans la formule, ces évolutions contribuent respectivement de +3,14 et −1,73 point au gain moyen. Sur ALECTOR, le score moyen passe de 80,61 à 87,88 et les deux composantes favorisent les versions simplifiées.

Avec le build Windows et les tests activés, la cible `cytextlab-readability-eval` exécute la DLL sur un manifeste de paires. Le script vérifie les empreintes des archives, préserve le texte des archives, puis génère `pair-scores.tsv` et `summary.json`. CLEAR est disponible pour la recherche. Les archives restent dans `out/` et les résultats ne contiennent que les identifiants et les mesures. [Conditions indiquées dans l’article CLEAR](https://aclanthology.org/W18-7002.pdf)

```sh
mkdir -p out/readability-corpus-fr
curl -fL http://natalia.grabar.free.fr/ress/cochrane.tar.gz -o out/readability-corpus-fr/cochrane.tar.gz
curl -fL https://huggingface.co/datasets/CATIE-AQ/frenchSIMPLIFICATION/resolve/dc498b3aa0bb14a1b36c9507b7867647300a06d8/data/train-00000-of-00001.parquet -o out/readability-corpus-fr/catie-train.parquet
python -m pip install pyarrow
python -B tests/evaluate_readability_corpus.py cochrane out/readability-corpus-fr/cochrane.tar.gz build/cytextlab-readability-eval.exe build/plugins out/readability-corpus-fr/cochrane
python -B tests/evaluate_readability_corpus.py alector out/readability-corpus-fr/catie-train.parquet build/cytextlab-readability-eval.exe build/plugins out/readability-corpus-fr/alector
```

#### Comparaison des indices Kandel–Moles, Gunning–Conquet et LIX

`readability.fr.gunning_conquet` applique l’adaptation de Gunning par André Conquet pour le français. Son score de difficulté vaut `0,4 × (mots par phrase + pourcentage de mots de plus de trois syllabes)`. Il utilise la même estimation des syllabes que Kandel–Moles. Le JSON de Gunning–Conquet inclut `words_over_three_syllables` et `percent_words_over_three_syllables`. [Formule dans le guide de la Société française de santé publique](https://www.sfsp.fr/images/docs/lire_et_ecrire/la_collection_sante_societe/Guide-complet.pdf)

La DLL 1.2.0 ajoute `readability.fr.lix`. Le LIX additionne les mots par phrase et le pourcentage de mots de plus de six lettres. Il compte les lettres Unicode sans estimation des syllabes. Les accents décomposés, les apostrophes et les autres signes de ponctuation n’ajoutent pas de lettre. Les trois indices utilisent la même segmentation ICU et excluent les tokens numériques. Le JSON du LIX inclut `words_over_six_letters` et `percent_words_over_six_letters`. Un score plus bas correspond à une lecture estimée plus facile pour Gunning–Conquet et LIX. [Application du LIX au français](https://journals.sagepub.com/doi/10.3233/FAIA251224)

Les trois indices ont été exécutés sur les mêmes 4 922 paires. Les sorties de Kandel–Moles et de Gunning–Conquet reproduisent à l’octet près celles du précédent essai. Le tableau indique le sens de l’évolution pour chaque paire selon l’échelle de l’indice.

| Corpus | Indice | Version simplifiée jugée plus facile | Égalité | Version simplifiée jugée plus difficile | Score moyen, original → simplifié |
| --- | --- | ---: | ---: | ---: | ---: |
| CLEAR–Cochrane | Kandel–Moles | 2 246 (58,9 %) | 0 | 1 568 | 47,39 → 48,80 |
| CLEAR–Cochrane | Gunning–Conquet | 1 754 (46,0 %) | 0 | 2 060 | 12,37 → 12,58 |
| CLEAR–Cochrane | LIX | 1 639 (43,0 %) | 0 | 2 175 | 58,06 → 59,07 |
| ALECTOR | Kandel–Moles | 761 (68,7 %) | 107 | 240 | 80,61 → 87,88 |
| ALECTOR | Gunning–Conquet | 721 (65,1 %) | 249 | 138 | 7,03 → 5,55 |
| ALECTOR | LIX | 705 (63,6 %) | 158 | 245 | 40,37 → 35,33 |

Sur CLEAR, les phrases plus longues ajoutent 0,68 point au score de difficulté de Gunning–Conquet. Le recul des mots de plus de trois syllabes retranche 0,48 point. Sur ALECTOR, Gunning–Conquet produit 249 égalités. Parmi les 859 paires où son score change, il classe la version simplifiée comme plus facile dans 83,9 % des cas.

Pour le LIX, les résumés CLEAR passent de 19,99 à 21,70 mots par phrase et de 38,07 % à 37,37 % de mots longs. L’allongement des phrases l’emporte et le score moyen augmente de 1,00 point. Le score moyen baisse de 5,04 points sur ALECTOR. Les trois indices classent ensemble la version simplifiée comme plus facile sur 1 237 paires CLEAR et 494 paires ALECTOR.

Pour reproduire les trois séries, exécuter les commandes ci-dessus avec un dossier de sortie par indice et l’option `--method kandel_moles`, `--method gunning_conquet` ou `--method lix`. La colonne `gain` du TSV donne la variation brute du score, de l’original au simplifié.

## Télécharger et utiliser des modèles

| Option CMake | Dépendance | Fonction |
| --- | --- | --- |
| `CYTEXTLAB_WITH_CURL=ON` | libcurl 7.85 ou ultérieur | Téléchargement HTTPS dans le cache |
| `CYTEXTLAB_WITH_ONNX=ON` | ONNX Runtime C++ | Exécution CPU d’un classifieur sur des identifiants de tokens |
| `CYTEXTLAB_WITH_UDPIPE=ON` | Bibliothèque C++ UDPipe | Tokenisation, lemmes, catégories grammaticales et dépendances |
| `CYTEXTLAB_WITH_XLMR=ON` | ONNX Runtime C++ 1.22 ou ultérieur, SentencePiece C++ | Détecteurs ALMAnaCH et DetectRL-X pour les textes en français |

`ONNXRuntime_ROOT` et `UDPipe_ROOT` peuvent pointer vers les installations contenant les en-têtes et bibliothèques nécessaires. Le paquet UDPipe amont fournit un en-tête et une source C++ amalgamée dans `src_lib_only`. Compiler cette source en bibliothèque avec la même chaîne que CyTextLab, puis placer la bibliothèque et l’en-tête dans `lib/` et `include/` sous `UDPipe_ROOT`. La bibliothèque peut aussi être placée à la racine du paquet d’origine.

L’application hôte choisit un modèle et fournit à `ModelStore` son identifiant, sa version, sa licence et les artefacts attendus avec leur SHA-256. Elle appelle `store.install(spec, cytextlab::fetch_https)` si libcurl est activé, ou fournit son propre `ArtifactFetcher`. `install` vérifie tous les artefacts avant de rendre le dossier du modèle disponible. `locate` vérifie une installation existante pour la retrouver hors ligne. Le téléchargement s’effectue uniquement lors d’un appel explicite et ne transmet aucun texte analysé.

`make_https_fetcher({chemin_vers_le_bundle_PEM})` permet d’utiliser un bundle de certificats de confiance explicite lorsque le magasin accessible à libcurl est différent de celui de l’hôte.

`OnnxAiDetector` prend le chemin du modèle et un tokenizer C++ correspondant à son vocabulaire. Il fournit au modèle des tenseurs `int64` de forme `[1, n]` et attend un ou deux logits `float`. Les noms des entrées, l’indice de la classe positive, la limite de tokens et le seuil sont configurables. `UdpipeAnalyzer` ouvre un fichier de modèle UDPipe et restitue les annotations avec leurs positions dans le texte.

`LinearAiDetector` charge un modèle logistique externe. Les poids s’entraînent sur les variables exposées par `ai_features`. Le format `CYTEXTLAB_LINEAR_V1` commence par les champs `id`, `version`, `locale`, `min_words`, `threshold`, `bias`, dans cet ordre. Chaque coefficient occupe ensuite une ligne `weight nom_de_variable coefficient` avec des décimales à point. Les deux détecteurs peuvent s’abstenir, notamment sur un texte trop court ou une langue hors périmètre. La qualité des signaux dépend du modèle et de sa validation sur le corpus cible.

### Détecteurs XLM-R

Activer `CYTEXTLAB_WITH_XLMR` pour l’inférence et `CYTEXTLAB_WITH_CURL` pour le téléchargement HTTPS. L’option `CYTEXTLAB_WITH_ALMANACH` active aussi ce moteur pour les projets existants. CMake accepte `SentencePiece_ROOT` pour localiser SentencePiece. Chaque modèle occupe environ 1,12 Go dans le cache externe. CyTextLab exécute l’inférence sur CPU avec ONNX Runtime et le tokenizer SentencePiece publié avec les deux modèles. [SentencePiece](https://github.com/google/sentencepiece)

| Modèle | Licence des poids | Révision |
| --- | --- | --- |
| `almanach_xlmr_model()` | MIT | [`e7bc810`](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy/tree/e7bc8107ddd1486b43cc9fe76ca647e70fb365f0) |
| `detectrl_x_model()` | Apache 2.0 | [`76649a0`](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All/tree/76649a0257a812a81cf36b5de9cc5f2430aeaa7f) |

```cpp
const cytextlab::ModelStore store("model-cache");
(void)store.install(cytextlab::almanach_xlmr_model(), cytextlab::fetch_https);
const auto detector = cytextlab::make_almanach_xlmr_detector(store);
const auto document = cytextlab::Document::from_file("article.txt", {"fr"});
const auto result = detector->assess(document);
```

Pour DetectRL-X, utiliser `detectrl_x_model()` à l’installation et `make_detectrl_x_detector(store)` à l’ouverture. Son affinage multilingue couvre le français. [Article DetectRL-X](https://aclanthology.org/2026.acl-long.1773/), [poids publiés](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All)

L’installation est explicite. Une fois le cache rempli, l’application peut ouvrir le détecteur et analyser les textes hors ligne. Le seuil par défaut est de 0,5. Le détecteur s’abstient sous 50 mots ou au-delà de 512 tokens du modèle, marqueurs de début et de fin compris.

### Évaluation en français

Les deux détecteurs C++ ont été exécutés sur les **97 réponses** du corpus hOUPSh v1 au seuil de 0,5. Les étiquettes humaines et ChatGPT proviennent du corpus, qui porte sur des questions d’informatique en français. [Article hOUPSh](https://aclanthology.org/2024.lrec-main.919/), [Archive originale](https://zenodo.org/api/records/10853531/files/hOUPSh-V1.zip/content)

| Mesure | ALMAnaCH | DetectRL-X |
| --- | ---: | ---: |
| Faux positifs parmi les réponses humaines classées | 12/37 (32,4 %) | 4/37 (10,8 %) |
| Détections parmi les réponses ChatGPT classées | 48/48 (100 %) | 24/48 (50,0 %) |
| Réponses ChatGPT classées sans signal IA | 0 | 24 |
| Abstentions, mêmes réponses dans les deux cas | 12 | 12 |

DetectRL-X a produit huit faux positifs de moins et a manqué 24 réponses générées supplémentaires. Les 12 abstentions se répartissent entre 7 textes sous le seuil de longueur et 5 au-delà de la capacité du modèle. La préparation préserve les deux réponses distinctes que l’archive identifie par `26-1`. Lors du test précédent, leur collision de nom avait remplacé la réponse générée par une réponse humaine trop courte, ce qui avait ajouté une abstention parmi les réponses étiquetées ChatGPT.

Avec les mêmes entrées SentencePiece, l’écart absolu maximal entre ONNX et PyTorch était inférieur à `8,5 × 10⁻⁸` sur 11 réponses ALMAnaCH, et à `1,3 × 10⁻⁶` sur 8 réponses DetectRL-X. Le tokenizer rapide JSON d’ALMAnaCH a produit des séquences différentes lors de cette vérification.

Pour reproduire le test, compiler `cytextlab-almanach-eval` avec `CYTEXTLAB_BUILD_TESTS=ON`. Le script de préparation du corpus utilise Python 3.10 ou ultérieur. Le téléchargement de l’archive et celui du modèle sont déclenchés par ces commandes.

```sh
python tests/prepare_houpsh.py out/houpsh
build/cytextlab-almanach-eval out/model-cache out/houpsh/manifest.tsv --model almanach --download > out/almanach-evaluation.tsv
build/cytextlab-almanach-eval out/model-cache out/houpsh/manifest.tsv --model detectrl-x --download > out/detectrl-x-evaluation.tsv
```

Avec un cache déjà rempli, lancer l’évaluation en omettant `--download`. Un bundle de certificats PEM peut être fourni après `--download`.

#### Comparaison à taux de faux positifs égal

Le balayage teste tous les changements de décision sur les 85 réponses classées par les deux modèles. Pour chacun des 38 nombres de faux positifs possibles parmi les 37 réponses humaines classées, il retient séparément le seuil qui détecte le plus de réponses générées. Les scores égaux restent groupés.

| Faux positifs | Taux observé | Générations détectées par ALMAnaCH | Générations détectées par DetectRL-X |
| ---: | ---: | ---: | ---: |
| 0 | 0 % | 11/48 | 1/48 |
| 1 | 2,7 % | 11/48 | 17/48 |
| 2 | 5,4 % | 12/48 | 17/48 |
| 3 | 8,1 % | 16/48 | 22/48 |
| 4 | 10,8 % | 19/48 | 26/48 |
| 5 | 13,5 % | 27/48 | 27/48 |
| 6 | 16,2 % | 31/48 | 27/48 |
| 12 | 32,4 % | 48/48 | 41/48 |

DetectRL-X détecte davantage de générations entre 1 et 4 erreurs humaines. ALMAnaCH en détecte davantage à zéro erreur et de 6 à 26 erreurs. Les seuils sont sélectionnés et évalués sur hOUPSh. Les taux observés décrivent cet échantillon.

```sh
python tests/sweep_xlmr_thresholds.py out/almanach-evaluation.tsv out/detectrl-x-evaluation.tsv > out/threshold-comparison.tsv
```

#### Transfert des seuils sur HC3 French OOD

Le corpus de transfert contient 203 réponses humaines distinctes issues de FAQ gouvernementales francophones et 113 réponses générées directement en français par ChatGPT. La préparation conserve le texte de chaque réponse et retire 32 doublons exacts du volet FAQ-Gouv. Une comparaison des empreintes des réponses a confirmé que cette sélection et hOUPSh ne contenaient aucun texte identique. Les deux volets proviennent du corpus d’évaluation hors domaine publié avec l’étude ALMAnaCH. [Fiche de HC3 French OOD](https://huggingface.co/datasets/almanach/hc3_french_ood), [article ALMAnaCH](https://aclanthology.org/2023.jeptalnrecital-long.2/)

Le script applique les 38 couples de seuils hOUPSh conservés dans `tests/fixtures/houpsh_xlmr_thresholds.tsv`. Il calcule les taux de faux positifs et les détections sur le nouveau corpus sans recalibrage. Le seuil compare le score en pleine précision selon la même règle que l’API C++.

Les deux modèles ont classé les mêmes 237 réponses sur 316, dont 125 humaines et 112 générées. Ils se sont abstenus sur 79 réponses, dont 77 sous 50 mots et 2 au-delà de 512 tokens. Dans le tableau, le taux hOUPSh sert à identifier le couple de seuils. Les autres colonnes mesurent les erreurs et détections sur HC3 French OOD.

| Taux observé sur hOUPSh | Faux positifs ALMAnaCH sur 125 | Détections ALMAnaCH sur 112 | Faux positifs DetectRL-X sur 125 | Détections DetectRL-X sur 112 |
| ---: | ---: | ---: | ---: | ---: |
| 0 % | 0 | 12 | 0 | 5 |
| 2,7 % | 0 | 13 | 2 | 25 |
| 5,4 % | 0 | 18 | 2 | 25 |
| 8,1 % | 0 | 26 | 5 | 28 |
| 10,8 % | 0 | 38 | 9 | 33 |
| 16,2 % | 0 | 46 | 12 | 39 |
| 32,4 % | 10 | 112 | 49 | 83 |

L’égalité des taux de faux positifs mesurés sur hOUPSh se perd pour la plupart des couples de seuils. Aux trois premiers points non nuls, DetectRL-X détecte davantage de réponses générées et déclenche davantage de fausses alertes. Au point hOUPSh de 10,8 %, ALMAnaCH obtient à la fois davantage de détections et moins de fausses alertes. Les classes diffèrent aussi par leur source. Les réponses humaines sont institutionnelles et les réponses ChatGPT sont conversationnelles.

```sh
python tests/prepare_hc3_french_ood.py out/hc3-fr
build/cytextlab-almanach-eval out/model-cache out/hc3-fr/manifest.tsv --model almanach > out/hc3-almanach.tsv
build/cytextlab-almanach-eval out/model-cache out/hc3-fr/manifest.tsv --model detectrl-x > out/hc3-detectrl-x.tsv
python -B tests/evaluate_xlmr_fixed_thresholds.py tests/fixtures/houpsh_xlmr_thresholds.tsv out/hc3-almanach.tsv out/hc3-detectrl-x.tsv > out/hc3-fixed-threshold-results.tsv
```

#### Transfert sur des sujets appariés

Le volet français du corpus de Schaaff, Schlippe et Mindner fournit 100 extraits humains de Wikipédia et un texte GPT-3.5 généré à partir de chaque même titre avec le prompt de base. Le rapprochement vérifie le titre français, son équivalent anglais et la catégorie. Les textes sont lus tels que publiés, et les 100 sujets sont répartis entre dix catégories. Une comparaison des empreintes a confirmé l’absence de texte identique dans les corpus hOUPSh et HC3 French OOD évalués ici. [Corpus de l’équipe IU](https://github.com/iu-ai-research/human-AI-generatedTextCorpus/tree/32805de1dbcec98b6bd965029be5481acf2a31e9), [article ICNLSP](https://aclanthology.org/2023.icnlsp-1.1/)

Le premier essai retient les 61 paires dont les deux textes obtiennent un score des deux modèles. Sur les 200 textes, 35 extraits humains et 6 textes GPT-3.5 dépassent 512 tokens. Cela exclut 39 sujets, dont 2 où les deux textes dépassent la limite. Dans les paires retenues, les longueurs médianes sont de 234 mots pour les textes humains et 274 mots pour les textes générés.

| Taux observé sur hOUPSh | Faux positifs ALMAnaCH sur 61 | Détections ALMAnaCH sur 61 | Faux positifs DetectRL-X sur 61 | Détections DetectRL-X sur 61 |
| ---: | ---: | ---: | ---: | ---: |
| 0 % | 0 | 0 | 0 | 32 |
| 2,7 % | 0 | 0 | 4 | 46 |
| 8,1 % | 0 | 3 | 4 | 49 |
| 10,8 % | 0 | 15 | 4 | 52 |
| 16,2 % | 0 | 29 | 5 | 53 |
| 24,3 % | 0 | 47 | 8 | 57 |
| 32,4 % | 19 | 61 | 13 | 57 |

Le couple correspondant à zéro faux positif sur hOUPSh donne zéro fausse alerte sur les 61 textes humains chez les deux modèles. DetectRL-X détecte 32 textes générés à ce couple, et ALMAnaCH zéro. Sur HC3 French OOD, ce même couple donnait l’avantage à ALMAnaCH. Les 38 couples de seuils ont été appliqués sans recalibrage, avec les poids chargés depuis le cache externe.

```sh
python tests/prepare_iu_paired_french.py out/iu-fr
build/cytextlab-almanach-eval out/model-cache out/iu-fr/manifest.tsv --model almanach > out/iu-almanach.tsv
build/cytextlab-almanach-eval out/model-cache out/iu-fr/manifest.tsv --model detectrl-x > out/iu-detectrl-x.tsv
python -B tests/evaluate_xlmr_fixed_thresholds.py tests/fixtures/houpsh_xlmr_thresholds.tsv out/iu-almanach.tsv out/iu-detectrl-x.tsv --pairs out/iu-fr/pairs.tsv > out/iu-fixed-threshold-results.tsv
```

##### Évaluation des 100 paires avec découpage

L’option `--chunk-long` convertit chaque document en tokens une seule fois et découpe les séquences qui dépassent 512 tokens en blocs contigus sans chevauchement. Chaque bloc contient au maximum 510 tokens de texte et les deux marqueurs XLM-R. La moyenne pondère chaque score de bloc par son nombre de tokens de texte. Dans l’API C++20, `XlmrLongText::chunk` active ce mode pour les deux modèles.

Les deux modèles évaluent les 100 paires après découpage de 35 textes humains et 6 textes GPT-3.5. Les 159 textes qui tenaient déjà dans une séquence retrouvent exactement leurs scores précédents. Les 38 couples de seuils hOUPSh, établis sur des scores à une seule séquence, sont appliqués tels quels aux scores par document.

| Taux de faux positifs sur hOUPSh | Faux positifs ALMAnaCH sur 100 | Détections ALMAnaCH sur 100 | Faux positifs DetectRL-X sur 100 | Détections DetectRL-X sur 100 |
| ---: | ---: | ---: | ---: | ---: |
| 0 % | 0 | 0 | 0 | 53 |
| 2,7 % | 0 | 0 | 5 | 78 |
| 8,1 % | 0 | 3 | 5 | 85 |
| 10,8 % | 0 | 25 | 6 | 90 |
| 16,2 % | 0 | 44 | 7 | 91 |
| 24,3 % | 0 | 72 | 14 | 95 |
| 32,4 % | 30 | 100 | 25 | 96 |

Au couple correspondant à zéro faux positif sur hOUPSh, DetectRL-X retrouve les 32 détections du premier essai et détecte 21 textes générés parmi les 39 paires réintégrées. Sur ce corpus, parmi les seuils prédéfinis qui donnent zéro faux positif, le maximum observé est de 72 détections pour ALMAnaCH et 53 pour DetectRL-X. Ces maxima correspondent à des points hOUPSh distincts, respectivement 24,3 % et 0 %.

```sh
build/cytextlab-almanach-eval out/model-cache out/iu-fr/manifest.tsv --model almanach --chunk-long > out/iu-chunked-almanach.tsv
build/cytextlab-almanach-eval out/model-cache out/iu-fr/manifest.tsv --model detectrl-x --chunk-long > out/iu-chunked-detectrl-x.tsv
python -B tests/evaluate_xlmr_fixed_thresholds.py tests/fixtures/houpsh_xlmr_thresholds.tsv out/iu-chunked-almanach.tsv out/iu-chunked-detectrl-x.tsv --pairs out/iu-fr/pairs.tsv > out/iu-chunked-fixed-threshold-results.tsv
```

##### Validation sur des questions parlementaires françaises

Ce corpus apparie 100 réponses ministérielles publiées au Journal officiel en 2021 à 100 réponses générées par SmolLM3-3B Q4_K_M. Un tirage à graine fixe sélectionne les réponses officielles de 180 à 600 mots à partir de treize numéros de la DILA répartis sur l’année. Pour chaque paire, SmolLM3 reçoit le titre et le texte de la question parlementaire d’origine. La consigne fixe le registre administratif et une longueur cible arrondie à 50 mots près à partir de la réponse officielle. Les réponses ministérielles ne sont pas transmises au générateur. [Données du Journal officiel, Licence Ouverte](https://www.data.gouv.fr/datasets/questions-reponses-de-l-assemblee-nationale), [SmolLM3-3B, Apache 2.0](https://huggingface.co/HuggingFaceTB/SmolLM3-3B)

Les seuils choisis sur l’essai précédent sont appliqués avant toute comparaison sur ce corpus. Le point ALMAnaCH correspond à 9 faux positifs sur 37 dans hOUPSh (`0.9999921368842487`). Le point DetectRL-X correspond à 0 sur 37 (`0.9999576745195875`). Les deux détecteurs utilisent `--chunk-long` avec la même agrégation par document que pour le corpus IU.

Le découpage concerne 70 réponses officielles et 73 réponses générées. Les longueurs médianes mesurées par le tokenizer XLM-R, marqueurs compris, sont respectivement de 613,5 et 599 tokens. La vérification après normalisation n’a trouvé aucun texte identique dans les corpus hOUPSh, HC3 French OOD et IU déjà évalués.

| Modèle | Faux positifs sur hOUPSh | Faux positifs sur 100 réponses officielles | Détections sur 100 générations | Détections sur 73 générations découpées |
| --- | ---: | ---: | ---: | ---: |
| ALMAnaCH | 24,3 % | 0 | 16 | 7 |
| DetectRL-X | 0 % | 0 | 18 | 4 |

Les deux modèles retrouvent zéro faux positif sur les 100 réponses officielles. Six générations sont détectées par les deux modèles. Le rappel passe de 72 % à 16 % pour ALMAnaCH et de 53 % à 18 % pour DetectRL-X entre les extraits encyclopédiques appariés à GPT-3.5 et les réponses parlementaires appariées à SmolLM3.

Pour reproduire la génération, importer le [GGUF SmolLM3 Q4_K_M](https://huggingface.co/ggml-org/SmolLM3-3B-GGUF/tree/4965cb6) dans Ollama sous le nom `cytextlab-smollm3:q4-k-m` avec un `Modelfile` contenant `FROM /chemin/vers/SmolLM3-Q4_K_M.gguf`. Le script vérifie l’empreinte du GGUF et sauvegarde les requêtes ainsi que les sorties. Les poids du générateur et des détecteurs sont chargés depuis leurs caches externes.

```sh
python -B tests/prepare_assemblee_paired_french.py collect out/assemblee-fr
python -B tests/prepare_assemblee_paired_french.py generate out/assemblee-fr
build/cytextlab-almanach-eval out/model-cache out/assemblee-fr/corpus/manifest.tsv --model almanach --chunk-long > out/assemblee-fr/almanach-scores.tsv
build/cytextlab-almanach-eval out/model-cache out/assemblee-fr/corpus/manifest.tsv --model detectrl-x --chunk-long > out/assemblee-fr/detectrl-x-scores.tsv
python -B tests/evaluate_xlmr_fixed_thresholds.py tests/fixtures/houpsh_xlmr_thresholds.tsv out/assemblee-fr/almanach-scores.tsv out/assemblee-fr/detectrl-x-scores.tsv --pairs out/assemblee-fr/corpus/pairs.tsv --points 9 0 > out/assemblee-fr/fixed-threshold-results.tsv
```

## Licences

Le code CyTextLab est sous licence MIT. Le cœur utilise ICU4C et PicoSHA2. Les adaptateurs optionnels utilisent libcurl, ONNX Runtime et UDPipe. Les fichiers de modèle, les tokenizers et les corpus ont leurs propres conditions. Choisir des artefacts ouverts dont les droits permettent l’usage et la redistribution prévus. Les modèles UDPipe distribués par l’amont peuvent porter une restriction non commerciale.

- [Licence ICU4C](https://unicode-org.github.io/icu-docs/legal/), [PicoSHA2 MIT](https://github.com/okdshin/PicoSHA2/blob/161cb3fc4170fa7a3eca9e582cebd27cc4d1fe29/LICENSE)
- [Licence libcurl](https://curl.se/docs/copyright.html), [ONNX Runtime MIT](https://github.com/microsoft/onnxruntime/blob/main/LICENSE), [SentencePiece Apache 2.0](https://github.com/google/sentencepiece/blob/master/LICENSE), [UDPipe MPL 2.0](https://github.com/ufal/udpipe/blob/master/LICENSE), [licences des modèles UDPipe](https://ufal.mff.cuni.cz/udpipe/1/models)

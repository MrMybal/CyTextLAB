<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/fr/overview">Manuel hors ligne</a><br>
      <a href="https://github.com/MrMybal/CyTextLAB">Dépôt</a><br>
      <a href="https://github.com/MrMybal/CyTextLAB/releases/tag/v0.2.1">Télécharger la 0.2.1</a><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyTextLab</strong></td>
    <td width="300" align="right" valign="top">
      <sub>Licence du projet</sub><br><a href="LICENSE"><strong>MIT</strong></a><br>
      <a href="VERSION.fr.md">Bibliothèque et application 0.2.1</a><br>
      <strong>En développement</strong>
    </td>
  </tr>
</table>

# CyTextLab

CyTextLab examine des textes, compare des documents et exporte des résultats structurés. Il comprend une bibliothèque C++20, un panneau CyUI intégrable, une application de bureau et un serveur MCP local pour Windows et Linux. [Notes de version](VERSION.fr.md)

## Ce que permet CyTextLab

- Ouvrir des fichiers texte, Markdown, PDF, Word (DOCX), OpenDocument, e-mail (EML) et HTML. Les propriétés du fichier, comme l’auteur, les dates ou les relais de messagerie, sont conservées en métadonnées.
- Repérer les caractères cachés, les messages dissimulés dans des caractères invisibles, les traces d’encodage, les habitudes typographiques mélangées et les données encodées. Chaque observation renvoie à sa position dans la visionneuse.
- Explorer les fréquences, les concordances et la structure ; mesurer les ruptures de style ; comparer deux documents ; attribuer un texte à des auteurs candidats avec le Delta de Burrows ; casser des chiffrements de César et de Vigenère.
- Conserver une enquête dans un dossier avec les empreintes des documents et des annotations, puis exporter un rapport d’expertise HTML imprimable ou un rapport JSON.
- Exécuter les outils de lisibilité du français et les détecteurs facultatifs ALMAnaCH et DetectRL-X. Le panneau **Modèles** retrouve et installe leurs fichiers via CyModelHub. Les installations locales vérifiées restent utilisables.
- Essayer les [documents de démonstration](documents-test/README.md), avec des textes humains et générés appariés et des exemples de chiffrement classique.

---

## Installation

La bibliothèque demande CMake 3.21 ou ultérieur, un compilateur C++20 et ICU4C 67 ou ultérieur avec `uc` et `i18n`. Clonez le dépôt et exécutez ces commandes à sa racine.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

L’application Windows x64 demande CMake 3.24 ou ultérieur, CyUI et un runtime CPython embarquable privé avec CyToolsCore 0.14.0. Préparez-le avec [prepare_runtime.py](app/cytools/prepare_runtime.py), configurez avec `CYTEXTLAB_BUILD_APP=ON`, puis installez la compilation. Ouvrez `bin/CyTextLab.exe`, puis choisissez **Aide → Manuel** ou appuyez sur **F1**. [Commandes de compilation Windows](docs/reference-technique.fr.md#interface-intégrable-et-application-windows)

Le setup Windows propose `%LOCALAPPDATA%\Programs\CyTextLab` pour l’utilisateur courant. Vous pouvez choisir un autre dossier dans lequel vous avez les droits d’écriture.

### Linux x64 (Ubuntu 24.04)

Le setup `.run` propose `~/.local/opt/CyTextLab` et permet de choisir un autre dossier accessible en écriture. Le paquet Debian utilise son emplacement géré sous `/opt`.

Installez le paquet Debian avec `sudo apt install ./CyTextLab-0.2.1-linux-x64.deb`, puis ouvrez CyTextLab depuis le menu des applications ou lancez `/opt/mrmybal.cytextlab/bin/CyTextLab`. Pour la version portable, extrayez `CyTextLab-0.2.1-linux-x64-portable.zip` et lancez `bin/CyTextLab` dans le dossier extrait. Sous Ubuntu 24.04, l’archive utilise les bibliothèques ICU du système et Zenity pour les boîtes de dialogue. Au besoin, installez-les avec `sudo apt install libicu74 zenity`.

L’application Linux utilise SDL3 et inclut l’analyse de documents, les indices de lisibilité du français, les dossiers d’enquête, les rapports et le manuel hors ligne (**F1**). Le gestionnaire des détecteurs et le compagnon CyToolsCore sont disponibles dans la distribution Windows.

Pour compiler, utilisez les [sources de CyUI 1.3.0 à la révision requise](https://github.com/MrMybal/CyImgui_Interface/tree/1e9ed1f5fb6981fb54644184766c44a3cb93691e). Sous Ubuntu, installez `build-essential cmake ninja-build libicu-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libgl-dev dpkg-dev zenity xvfb xauth`. Utilisez un paquet de développement SDL3 3.4+ ou laissez CMake compiler la révision SDL3 prévue.

```sh
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCYTEXTLAB_BUILD_APP=ON -DCYTEXTLAB_CYUI_SOURCE_DIR=/chemin/vers/CyUI
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
xvfb-run -a build-linux/app/CyTextLab --smoke
```

| Intégration | Point d’entrée |
| --- | --- |
| Bibliothèque C++ | Lier `CyTextLab::CyTextLab` via `find_package` ou `add_subdirectory` |
| Panneau intégrable | Activer `CYTEXTLAB_BUILD_UI` et lier `CyTextLab::UI` |
| MCP | Configurer `bin/CyTextLabNativeMCP.exe` sous Windows ou `bin/CyTextLabNativeMCP` sous Linux avec `--stdio`. [Guide MCP](Documentation/Documentation.html#/fr/mcp) |

Le [serveur MCP natif](docs/mcp-sdk.fr.md) est livré avec Code Mode et un index documentaire à la demande.

CyInstaller fournit les setups hors ligne Windows et Linux, le paquet Debian et les archives portables autonomes. Le mode GitHub utilise HTTPS et SHA-256. Le dépôt privé impose un téléchargement manuel avec un compte GitHub autorisé. Pour migrer depuis la 0.1.0 en Ed25519, sauvegardez `data/`, installez la 0.2.1 dans un dossier distinct, puis recopiez `data/settings/` et `data/models/`. [Préparer les distributions](docs/reference-technique.fr.md#distribuer-cytextlab-avec-cyinstaller)

---

## Licence

CyTextLab est sous licence MIT. Les composants redistribués conservent leurs notices complètes. [Licence MIT](LICENSE) · [Sources des composants](LICENCES/SOURCES.txt)

| Composant | Licence | Usage |
| --- | --- | --- |
| [ICU4C](https://github.com/unicode-org/icu) | [Unicode License v3](https://github.com/unicode-org/icu/blob/main/icu4c/LICENSE) | Segmentation et analyse Unicode |
| [PicoSHA2](https://github.com/okdshin/PicoSHA2) | [MIT](third_party/picosha2/LICENSE) | SHA-256 |
| [miniz](https://github.com/richgel999/miniz) inflate | [MIT](third_party/miniz/LICENSE) | Décompression DOCX, ODT et PDF |
| [CyUI](https://github.com/MrMybal/CyUI), [Dear ImGui](https://github.com/ocornut/imgui) | MIT | Application et panneau intégrable |
| [CyToolsCore](https://github.com/MrMybal/CyToolsCore), [CyMCPSDK](https://github.com/MrMybal/CyMCPSDK), nlohmann/json | [MIT](LICENCES/) | Compagnon, transport MCP et passerelle JSON |
| [CPython](https://github.com/python/cpython) | [PSF et notices incluses](https://github.com/python/cpython/blob/v3.13.9/LICENSE) | Runtime privé du compagnon |
| [CyDoc](https://github.com/MrMybal/CyDoc) | [MIT](LICENCES/CyDoc-MIT.txt) | Manuel hors ligne |
| ONNX Runtime, SentencePiece, libcurl, UDPipe | [MIT, Apache-2.0, licence curl, MPL-2.0](docs/reference-technique.fr.md#licences) | Moteurs facultatifs d’inférence, HTTPS et linguistique |
| [ALMAnaCH](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy), [DetectRL-X](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All) | MIT, Apache-2.0 | Fichiers de modèles facultatifs, installés à la demande |

## Références

- [Manuel hors ligne](Documentation/Documentation.html#/fr/overview)
- [Première analyse](Documentation/Documentation.html#/fr/overview/getting-started) · [Dépannage](Documentation/Documentation.html#/fr/troubleshooting)
- [Référence technique et évaluations en français](docs/reference-technique.fr.md)
- [Notes de recherche](RECHERCHE.md) · [Suivi des problèmes](https://github.com/MrMybal/CyTextLAB/issues)

<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/en/overview">Offline manual</a><br>
      <a href="https://github.com/MrMybal/CyTextLAB">Repository</a><br>
      <a href="https://github.com/MrMybal/CyTextLAB/releases/tag/v0.2.1">Download 0.2.1</a><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyTextLab</strong></td>
    <td width="300" align="right" valign="top">
      <sub>Project license</sub><br><a href="LICENSE"><strong>MIT</strong></a><br>
      <a href="VERSION.md">Library and Desktop Tool 0.2.1</a><br>
      <strong>In development</strong>
    </td>
  </tr>
</table>

# CyTextLab

CyTextLab examines texts, compares documents and exports structured results. It includes a C++20 library, an embeddable CyUI workspace, a desktop application and a local MCP server for Windows and Linux. [Version notes](VERSION.md)

## What you can do

- Open text, Markdown, PDF, Word (DOCX), OpenDocument, e-mail (EML) and HTML files. File properties such as author, dates and mail relays are kept as metadata.
- Find hidden characters, messages hidden in invisible characters, encoding traces, mixed typographic habits and encoded data. Every finding points to its position in the document viewer.
- Explore frequencies, concordances and structure; measure style shifts; compare two documents; attribute a text to candidate authors with Burrows's Delta; break Caesar and Vigenère ciphers.
- Keep an investigation in a case file with document fingerprints and annotations, then export a printable HTML expert report or a JSON report.
- Run the French readability tools and optional ALMAnaCH and DetectRL-X detectors. **Models** finds and installs their files through CyModelHub. Previously verified local installations remain usable.
- Try the [sample documents](documents-test/README.md), including paired human and generated texts and classical ciphers.

---

## Installation

The library needs CMake 3.21+, a C++20 compiler and ICU4C 67+ with `uc` and `i18n`. Clone the repository and run these commands from its root.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The Windows x64 application needs CMake 3.24+, CyUI and a private embeddable CPython runtime with CyToolsCore 0.14.0. Prepare it with [prepare_runtime.py](app/cytools/prepare_runtime.py), then configure with `CYTEXTLAB_BUILD_APP=ON` and install the build. Open `bin/CyTextLab.exe`, then choose **Help → Manual** or press **F1**. [Full Windows build commands](docs/reference-technique.fr.md#interface-intégrable-et-application-windows)

The Windows setup proposes `%LOCALAPPDATA%\Programs\CyTextLab` for the current user. You can choose another writable destination during setup.

### Linux x64 (Ubuntu 24.04)

The `.run` installer proposes `~/.local/opt/CyTextLab` and lets you choose another writable destination. The Debian package uses its package-managed location under `/opt`.

Install the Debian package with `sudo apt install ./CyTextLab-0.2.1-linux-x64.deb` and open CyTextLab from the application menu or run `/opt/mrmybal.cytextlab/bin/CyTextLab`. For portable use, extract `CyTextLab-0.2.1-linux-x64-portable.zip` and launch `bin/CyTextLab` in the extracted folder. On Ubuntu 24.04 the archive uses the system ICU libraries and Zenity for file dialogs. Install these with `sudo apt install libicu74 zenity` if needed.

The Linux desktop uses SDL3 and includes document analysis, French readability, case files, reports and the offline manual (**F1**). The detector manager and CyToolsCore companion are available in the Windows distribution.

Build with the [pinned CyUI 1.3.0 source](https://github.com/MrMybal/CyImgui_Interface/tree/1e9ed1f5fb6981fb54644184766c44a3cb93691e). On Ubuntu, install `build-essential cmake ninja-build libicu-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libgl-dev dpkg-dev zenity xvfb xauth`. Use an SDL3 3.4+ development package or let CMake build the pinned SDL3 source.

```sh
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCYTEXTLAB_BUILD_APP=ON -DCYTEXTLAB_CYUI_SOURCE_DIR=/path/to/CyUI
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
xvfb-run -a build-linux/app/CyTextLab --smoke
```

| Integration | Entry point |
| --- | --- |
| C++ library | Link `CyTextLab::CyTextLab` from `find_package` or `add_subdirectory` |
| Embeddable workspace | Enable `CYTEXTLAB_BUILD_UI` and link `CyTextLab::UI` |
| MCP | Configure the installed `bin/CyTextLabNativeMCP.exe` on Windows or `bin/CyTextLabNativeMCP` on Linux with `--stdio`. [MCP guide](Documentation/Documentation.html#/en/mcp) |

The [native MCP server](docs/mcp-sdk.fr.md) ships with Code Mode and an on-demand documentation index.

CyInstaller provides offline setups for Windows and Linux, a Debian package and autonomous portable archives. Release metadata uses GitHub over HTTPS and SHA-256 in GitHub mode. The private repository requires manual downloads with a GitHub account that has access. To move from the Ed25519-based 0.1.0, back up `data/`, install 0.2.1 in a separate directory, then copy `data/settings/` and `data/models/`. [Build the distributions (French)](docs/reference-technique.fr.md#distribuer-cytextlab-avec-cyinstaller)

---

## License

CyTextLab is licensed under MIT. See the project license and complete notices for redistributed components. [MIT license](LICENSE) · [Component sources](LICENCES/SOURCES.txt)

| Component | License | Use |
| --- | --- | --- |
| [ICU4C](https://github.com/unicode-org/icu) | [Unicode License v3](https://github.com/unicode-org/icu/blob/main/icu4c/LICENSE) | Unicode segmentation and analysis |
| [PicoSHA2](https://github.com/okdshin/PicoSHA2) | [MIT](third_party/picosha2/LICENSE) | SHA-256 |
| [miniz](https://github.com/richgel999/miniz) inflate | [MIT](third_party/miniz/LICENSE) | DOCX, ODT and PDF decompression |
| [CyUI](https://github.com/MrMybal/CyUI), [Dear ImGui](https://github.com/ocornut/imgui) | MIT | Desktop and embeddable workspace |
| [CyToolsCore](https://github.com/MrMybal/CyToolsCore), [CyMCPSDK](https://github.com/MrMybal/CyMCPSDK), nlohmann/json | [MIT](LICENCES/) | MCP companion, transport and JSON bridge |
| [CPython](https://github.com/python/cpython) | [PSF and bundled notices](https://github.com/python/cpython/blob/v3.13.9/LICENSE) | Private companion runtime |
| [CyDoc](https://github.com/MrMybal/CyDoc) | [MIT](LICENCES/CyDoc-MIT.txt) | Offline manual |
| ONNX Runtime, SentencePiece, libcurl, UDPipe | [MIT, Apache-2.0, curl license, MPL-2.0](docs/reference-technique.fr.md#licences) | Optional inference, HTTPS and linguistic backends |
| [ALMAnaCH](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy), [DetectRL-X](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All) | MIT, Apache-2.0 | Optional model files installed on demand |

## References

- [Offline manual](Documentation/Documentation.html#/en/overview)
- [First analysis](Documentation/Documentation.html#/en/overview/getting-started) · [Troubleshooting](Documentation/Documentation.html#/en/troubleshooting)
- [Technical reference and French-language evaluations](docs/reference-technique.fr.md)
- [Research notes](RECHERCHE.md) · [Issues](https://github.com/MrMybal/CyTextLAB/issues)

<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/en/overview">Offline manual</a><br>
      <a href="https://github.com/MrMybal/CyTextLAB">Repository</a><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyTextLab</strong></td>
    <td width="300" align="right" valign="top">
      <sub>Project license</sub><br><a href="LICENSE"><strong>MIT</strong></a><br>
      <a href="VERSION.md">Library and Desktop Tool 0.1.0</a><br>
      <strong>In development</strong>
    </td>
  </tr>
</table>

# CyTextLab

CyTextLab examines texts, compares documents and exports structured results. It includes a C++20 library, an embeddable CyUI workspace and a Windows desktop application with a local MCP companion. [Version notes](VERSION.md)

## What you can do

- Open text, Markdown, PDF, Word (DOCX), OpenDocument, e-mail (EML) and HTML files. File properties such as author, dates and mail relays are kept as metadata.
- Find hidden characters, messages hidden in invisible characters, encoding traces, mixed typographic habits and encoded data. Every finding points to its position in the document viewer.
- Explore frequencies, concordances and structure; measure style shifts; compare two documents; attribute a text to candidate authors with Burrows's Delta; break Caesar and Vigenère ciphers.
- Keep an investigation in a case file with document fingerprints and annotations, then export a printable HTML expert report or a JSON report.
- Run the French readability tools and optional ALMAnaCH and DetectRL-X detectors. Models install in `data/models/`. Choose a local or shared download cache under **Models → Installation storage**.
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

| Integration | Entry point |
| --- | --- |
| C++ library | Link `CyTextLab::CyTextLab` from `find_package` or `add_subdirectory` |
| Embeddable workspace | Enable `CYTEXTLAB_BUILD_UI` and link `CyTextLab::UI` |
| MCP | Configure the installed `bin/CyTextLabMCP.exe` with `--stdio`. [MCP guide](Documentation/Documentation.html#/en/mcp) |

CyInstaller builds the offline setup and manages Windows installations. [Package a signed release (French)](docs/reference-technique.fr.md#distribuer-cytextlab-avec-cyinstaller)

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
- [Technical reference and French-language evaluations](docs/reference-technique.fr.md)
- [Research notes](RECHERCHE.md) · [Issues](https://github.com/MrMybal/CyTextLAB/issues)

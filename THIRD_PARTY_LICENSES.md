# Third-party licences

The project's own code is under the MIT licence, see [`LICENSE`](LICENSE).

Bundled components:

| Component | Version | Role | Licence |
|---|---|---|---|
| Dear ImGui | `1.93.0 WIP` | user interface, GLFW/OpenGL 3 backend | MIT, [`msipsumonitor/external/imgui/LICENSE.txt`](msipsumonitor/external/imgui/LICENSE.txt) |
| ImPlot | `1.1 WIP` | charts | MIT, [`msipsumonitor/external/implot/LICENSE`](msipsumonitor/external/implot/LICENSE) |
| Roboto Medium (Christian Robertson / Google) | from Dear ImGui `misc/fonts` | interface font, embedded as `msipsumonitor/src/Assets/Fonts/roboto.h` | Apache 2.0, [`LICENSE-Roboto-Apache-2.0.txt`](msipsumonitor/src/Assets/Fonts/LICENSE-Roboto-Apache-2.0.txt) |

The font is an unmodified compressed copy made with `binary_to_compressed_c` from
Dear ImGui. System libraries (libusb, SQLite, libcurl, GLFW, OpenGL,
nlohmann/json) are not bundled and have their own licences.

MSI and MEG are trademarks of Micro-Star International. This project is not
affiliated with MSI and contains no MSI code, logo or artwork.

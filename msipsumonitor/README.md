# MsiPsuMonitor

Dear ImGui/ImPlot client of the local psud API, and the Plasma 6 widget
(`packaging/plasma/`). It opens neither USB nor SQLite.

```bash
cmake -S msipsumonitor -B msipsumonitor/build-release \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build msipsumonitor/build-release -j"$(nproc)"
```

Documentation: [application](../docs/MSIPSUMONITOR.md),
[widget](../docs/PLASMA_WIDGET.md).

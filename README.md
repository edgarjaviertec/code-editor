# Code Editor

Editor de código con motor C++20 común e interfaces nativas (AppKit y Cutefish). El nombre es
provisional.

## Compilar y probar el motor

Requiere CMake 3.22+, Ninja y un compilador C++20. Si no hay GoogleTest instalado, la primera
configuración lo descarga (necesita Git y red).

```sh
cmake -S . -B build/core -G Ninja -DEDITOR_UI=none -DBUILD_TESTING=ON
cmake --build build/core --parallel
ctest --test-dir build/core --output-on-failure --no-tests=error
```

## Referencias

Clones de solo lectura en `references/`, fuera de Git. La compilación no los necesita.

| Carpeta | URL | Revisión | Licencia |
| --- | --- | --- | --- |
| `text-editor` | https://github.com/cutefishos/text-editor | `485a6155599311c865f474e9c916c3dee718fc61` | BSD-3-Clause |
| `cutefish-toolkit` | https://github.com/cutefishos/cutefish-toolkit | `f1fefb9454c60481e312708382d3dbea0372b46f` | BSD-3-Clause |
| `filemanager` | https://github.com/cutefishos/filemanager | `cbbbbb950f3590953ec73111683d59b9047f0e78` | BSD-3-Clause |
| `cutefish-framework` | https://github.com/cutefishos/cutefish-framework | `a05d32d732013d46c87b9b2d92e9b72f220b248d` | BSD-3-Clause |

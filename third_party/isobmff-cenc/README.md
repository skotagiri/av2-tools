# isobmff-cenc overlay

CENC atoms in libisomedia style, kept here until they go upstream (MPEGGroup/isobmff).

- `src/`: new atom files, copied into `IsoLib/libisomediafile/src/`.
- `patches/*.patch`: `git apply` patches for existing files (`MP4Atoms.h/.c`, `CMakeLists.txt`, `saiz`).
  Generate them against the fetched tree after the sed patches in the root `CMakeLists.txt`.
- `apply.cmake`: run by the libisomedia `PATCH_COMMAND` when `BUILD_ENCRYPTION_TOOLS=ON`.

The patch step only runs when libisomedia is first populated. After changing the overlay or the
option, delete `<build>/_deps/libisomedia-*` and reconfigure.

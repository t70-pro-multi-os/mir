# mir

Each directory is one Debian source package (or packaging) with its own
`debian/` and its own history (`git log -- <directory>`); build one inside
its directory. Upstream changes come in with
`git subtree pull --prefix=<directory> <upstream> <branch>`.

| Directory | From |
|---|---|
| `mir1-packaging/` | t70-pro-multi-os/mir1-packaging (archived) |
| `mir2-packaging/` | t70-pro-multi-os/mir2-packaging (archived) |
| `mir-android2-platform/` | t70-pro-multi-os/mir-android2-platform (archived) |
| `lomiri-system-compositor/` | t70-pro-multi-os/lomiri-system-compositor (archived) |
| `qtmir/` | t70-pro-multi-os/qtmir (archived) |

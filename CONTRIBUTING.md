# Contributing

Open a pull request into `main` for every change, including release changes.
Push your work to a topic branch and merge through GitHub after the relevant
checks pass.

Keep upstream copyright and license notices. When editing an inherited GPL
source file, add the change date to its modification notice.

## Preparing a release

Run the Linux, Windows, and macOS workflows for the release commit. Packaging
checks load a LibreQuake map, save it, and reload it with both executables from
the extracted archives. Use the [local smoke suite](README.md#testing-and-packaging)
with your own Quake data for additional checks. Attach the verified archives,
which include matching source, to the prerelease. CI downloads LibreQuake and
the Windows runner's software OpenGL driver separately from the release archives.

To prepare an independent repository for publication, export the verified
source tree with `git archive` and make a new initial commit from that export
using your GitHub `noreply` address. This leaves the private repository's commit
metadata and Actions history in the private repository. The export excludes
the legacy MPath Winsock header and game data stays outside the release.

# Contributing to PDCFIX

Fixes, ideas and bug reports are welcome. You can work on your own copy (fork) without asking first.

## Branches

| Branch | What it is | Who changes it |
|---|---|---|
| `main` | The released version, or the one about to be released. Always builds and passes every test. | Only the owner, by merging `develop` or a `hotfix/` branch |
| `develop` | The next version. **Pull requests go here.** | Pull requests, and the owner |
| `deprecated-versions` | Archived snapshots of older releases (`deprecated versions/` alone). | Only `scripts/release.sh` |
| `feature/<topic>` | One new feature, made from `develop` | Whoever builds it |
| `fix/<topic>` | One bug fix, made from `develop` | Whoever fixes it |
| `docs/<topic>` | Only text | Whoever writes it |
| `hotfix/<topic>` | An urgent fix of the released version, made from `main`; merged into `main` **and** `develop` | The owner |

One topic per branch. Delete the branch once it is merged.

## Sending a pull request

1. Fork the repository, then start from `develop`:
   ```bash
   git clone https://github.com/<you>/ableton-pdc-fix.git
   cd ableton-pdc-fix
   git switch develop
   git switch -c fix/short-name
   ```
2. Make the change. [`AGENTS.md`](AGENTS.md) explains how the code is laid out and which rules it follows. The most
   important ones:
   - Never allocate, lock or read / write files on the audio thread.
   - Never open network ports or ask for special permissions.
   - Constants that exist in both Python and C++ must stay equal.
3. Add a test that fails without your change and describe it in [`docs/TESTING.md`](docs/TESTING.md), then run the checks:
   ```bash
   # Remote Script only: no build needed
   python3 -B -m unittest discover -s Remote_Script/tests

   # Everything (macOS; on Windows: VST3_Plugin/scripts/build_win.ps1)
   cmake -S VST3_Plugin -B VST3_Plugin/build-mac -DCMAKE_BUILD_TYPE=Release
   cmake --build VST3_Plugin/build-mac --target PDCFixer pdc_core_test pdc_null_test
   ctest --test-dir VST3_Plugin/build-mac -j4 --output-on-failure
   ```
4. Describe the change in `CHANGELOG.md` under the top version. Don't change the version number.
5. Open the pull request and choose **`develop`** as the base branch (GitHub suggests `main`).

GitHub then builds it on macOS and Windows, runs all tests, and builds the web preview. The owner reviews every pull
request before it is merged.

If you changed what happens inside Ableton Live, say which Live version and system you tried it on. The automatic
tests can't run Live.

## Reporting a bug

Open an issue with:
- your Ableton Live version and system (macOS or Windows),
- the PDCFIX version (shown at the bottom of `PDCFixer Control`),
- the effects on the track, in order,
- what the `LOG` box says, and what you expected.

Live's `Log.txt` helps, but it can contain names of your files and projects: check it before you attach it.

## What to work on

[`ROADMAP.md`](ROADMAP.md) starts with a list of everything that is still open. For anything big, open an issue first, so
two people don't build the same thing.

## License

Pull requests are accepted under the [Apache License 2.0](LICENSE), like the rest of the project.

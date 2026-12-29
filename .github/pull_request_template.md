<!-- Base branch: develop (not main). See CONTRIBUTING.md. -->

## What changes, and why


## How it was tested

- [ ] `python3 -B Remote_Script/tests/test_remote_script.py` and `test_wiring.py` pass
- [ ] `ctest` passes (only needed if `VST3_Plugin/` changed)
- [ ] A new test fails without this change
- [ ] Tried inside Ableton Live (version and system):

## Checklist

- [ ] One topic, and the base branch is `develop`
- [ ] `CHANGELOG.md` is updated, the version number is not
- [ ] Nothing on the audio thread allocates, locks, or reads / writes files
- [ ] Constants shared by Python and C++ are still equal

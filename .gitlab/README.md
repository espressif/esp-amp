# CI Setup for ESP-AMP

## Layout and jobs

- `*.yml` defines build, test and example jobs; `template.yml` contains shared configuration and SDK/target matrices.
- `emulator/` contains the Unity runner, UART bridge, release manager and legacy P4 boot asset preparation. Its unit tests are in `emulator/tests/`.
- `hardware/run_unity_tests.sh` runs physical-board tests.
- `common/check_unity_report.py` validates executed Unity cases for both test runners.

The build matrix covers ESP32-C5 on ESP-IDF 5.5–6.1 and ESP32-C6 and ESP32-P4 on ESP-IDF 5.3–6.1. Light-sleep builds apply to the LP-subcore targets, ESP32-C5 and ESP32-C6. Examples are build checks, and standalone subcore jobs verify and publish ELF/BIN/map artifacts.

Automatic runtime tests use ESP Emulator on ESP32-C6 and ESP32-P4 for the basic suite and on ESP32-C6 for light sleep. Tests run through UART0 using native reset. Each test receives its matching SDK and target build, including ROM/eFuse artifacts when needed for older P4 firmware.

The default `ESP_AMP_CI_SCOPE=auto` uses the merge request's target branch to select jobs from changed files. Pushes to `main` run the full matrix. For an explicit UI or API run, select `full` for the complete matrix or `lto` for the 20 C6 PURE_RTC LTO example builds across the five SDK versions.

Changes to an example trigger that example's build checks. Test app changes trigger the corresponding firmware and runtime jobs. Shared component changes trigger both families, and emulator tool or test dependency changes trigger the test family. Markdown and GitHub workflow changes alone require no GitLab jobs. The LTO jobs use each example's `sdkconfig.pure_rtc_lto`. See [Link Time Optimization](../docs/subcore_build_tips.md#link-time-optimization-lto) for the local build command.

Physical-board jobs are manual and reuse the UART firmware. USB Serial/JTAG console profiles are tested locally; see [Subcore console tests](../test_apps/esp_amp_stdio_tests/README.md).

## Local emulator tests

Install the Python dependencies from `test_apps/pyproject.toml` and activate the desired ESP-IDF environment. From the test application's directory, for example:

```sh
idf.py set-target esp32c6
idf.py build
idf.py merge-bin -o "$PWD/build/merged-flash.bin"
python /path/to/esp-amp/.gitlab/emulator/prepare_p4_pre_rev3_rom_and_efuse.py build
python /path/to/esp-amp/.gitlab/emulator/run_unity_tests.py --target esp32c6 --build-dir build
```

By default, the CI-tools job resolves the latest stable emulator release once per pipeline; all emulator jobs use that selection and verify the published archive SHA256. Set `ESP_EMULATOR_VERSION` to reproduce a specific release, or use `ESP_EMULATOR` for an installed local executable. Results are written to `BUILD_DIR/result.xml`, `BUILD_DIR/emulator.log` and `BUILD_DIR/test-logs/`; `BUILD_DIR/emulator-info.json` records the actual version and executable SHA256, plus the release URL and archive SHA256 for downloaded releases. A cached executable does not override the selected release.

Run CI-tool unit tests from the repository root with `python -m unittest discover -s .gitlab/emulator/tests -v`.

## Runners

Build and emulator jobs require a Docker runner tagged `esp-amp-local-docker`. Physical-board jobs require a runner tagged `tester` with access to the target's serial device. Match the tags and images in `template.yml`; keep registration credentials outside the repository.

For physical P4 timing validation with maincore PM enabled, use a fresh configuration from the basic app directory: `idf.py -B build_pm -D SDKCONFIG="$PWD/sdkconfig.pm_test" -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.pm" build`. Run its timing cases on a matching board; an existing configuration can override the defaults and silently omit the PM-only case. The test restores the maincore PM policy after switching between the revision-supported CPU frequencies. Use the appropriate local console configuration; this profile is not an additional automatic emulator matrix.

P4 test-app builds check each subcore ELF for absolute exports from the SDK's ROM libc/compiler-runtime scripts. This catches reintroducing those runtime symbols; hardware ROM exports remain available under the [ROM API ownership rules](../docs/rom_api.md). The check does not prove arbitrary indirect-call or application callback isolation.

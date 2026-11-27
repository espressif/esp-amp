# Subcore reload tests

Use this app for recovery tests that need a stopped or running subcore, two firmware images, or the one-shot loader configuration. Each Unity case starts after a board reset. The two test images share one subcore source. On the maincore, select a component by its Unity tag.

| Unity tag | Scope |
| --- | --- |
| [`sys_info`](main/test_sys_info.c) | Shared entries across subcore boots. |
| [`event`](main/test_event.c), [`sw_intr`](main/test_sw_intr.c) | Event delivery and interrupt listener lifetime. |
| [`queue`](main/test_queue.c) | Buffer ownership, ring reservation, reuse and isolation between pairs. |
| [`rpmsg`](main/test_rpmsg.c) | Endpoint delivery, local rebind and the effect of rebuilding the underlying rings. |
| [`rpc`](main/test_rpc.c) | Submission errors, reply matching and teardown with messages in flight. |
| [`loader`](main/test_loader.c) | Image validation and one-shot loading. |
| [`system`](main/test_system.c), [`panic`](main/test_panic.c) | System output and panic reporting across stop and restart. |
| [`bootstrap`, `integration`](main/lifecycle.c) | Boot retry, application recovery and resource use across repeated reloads. |

Cross-layer cases can have multiple tags. The Unity menu lists each case once under its full name.

From this directory with ESP-IDF exported, set `TARGET` and `PORT` for the board. Select the matching silicon revision and console for P4. Use a fresh build directory for each configuration.

```sh
idf.py -B build/$TARGET -DIDF_TARGET=$TARGET -DSDKCONFIG=$PWD/build/$TARGET/sdkconfig build
pytest -s pytest_esp_amp_reload_tests.py::test_subcore_reload --target $TARGET --port $PORT --embedded-services esp,idf --build-dir build/$TARGET --junitxml=reload.xml
```

Append `--reload-group event` to the pytest command to run only the Event case. Use any tag from the table that is present in your build. The serial log and JUnit XML show the name and result of each selected Unity case. To run one case manually, flash and monitor the same build, press Enter and select its number. Reset the board before selecting another case so the loader and shared memory start fresh.

The LP test configuration defaults to pure RTC images. For mixed RTC/HP SRAM, add `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.mixed"`. To test one-shot loading, append `;sdkconfig.one-shot` to the defaults list, using the mixed profile for an LP subcore.

# RPMsg addition clients

Three maincore tasks each send three additions to one subcore endpoint. Each task opens its own endpoint, sends the round number and its fixed operand, and checks the reply in its own FreeRTOS inbox. Clients 2 and 3 start first. Client 4 joins later. The subcore replies immediately to the source address of every request. Both profiles produce the same nine sums.

## Run

With ESP-IDF exported, set `TARGET` and `PORT` for the board.

```sh
idf.py set-target "$TARGET"
idf.py -p "$PORT" build flash monitor
```

### Reload the subcore

```sh
idf.py -B build/reload -DIDF_TARGET="$TARGET" -DSDKCONFIG="$PWD/build/reload/sdkconfig" -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.reload" build
idf.py -B build/reload -p "$PORT" flash monitor
```

In the reload profile the supervisor closes the queue pair and posts `LINK_DOWN` to each registered inbox before the late client joins. It stops the subcore, waits for the active tasks to delete their endpoints, then rebuilds RPMsg and starts the same image. A task can open an endpoint when the queues are attached and the subcore has announced its addition service. An interrupted client resumes at its first unfinished addition. Repeating an addition is safe because it has no side effects.

Compare `client_task()` with `supervisor_task()` in the [maincore example](maincore/main/app_main.c). The client chooses the operands and checks the result. The supervisor owns queue and RPMsg lifetime and discovers active clients from their registrations. The [subcore handler](subcore/main/main.c) uses the same request format and reply in both profiles.

Select interrupt or polling RX in each core's example configuration. To verify either profile, run `pytest -s pytest_rpmsg_send_recv.py --target "$TARGET" --port "$PORT" --embedded-services esp,idf --build-dir "$BUILD_DIR"` against its build directory.

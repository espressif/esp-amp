# RPC with a subcore client

One subcore client sends ten additions to the maincore server. The maincore signals which batch to run and services RPC until the client reports completion. Each client sends a one-way print request followed by an addition with a reply. Both profiles run indices 0 through 4 in the first batch and 5 through 9 in the second batch. The inputs, handlers, expected results and timeout handling are shared.

The subcore waits for the next batch after all five replies. The maincore can release and recreate its RPC server at this boundary. The reload profile closes the queues, stops the subcore, rebuilds the transport and starts the same image between batches. No pending command is replayed. See the [batch controller](maincore/main/app_main.c) and the [transport lifecycle](../common/demo_transport.c).

## Run

With ESP-IDF exported and `TARGET` and `PORT` set for the board, build either profile from this directory.

```sh
idf.py set-target "$TARGET"
idf.py -p "$PORT" build flash monitor
```

```sh
idf.py -B build/reload -DIDF_TARGET="$TARGET" -DSDKCONFIG="$PWD/build/reload/sdkconfig" -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.reload" build
idf.py -B build/reload -p "$PORT" flash monitor
```

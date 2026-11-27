# Virtqueue

On the maincore, `app_main` acts as the supervisor. It starts the producer and schedules two batches on a separate `receiver_task`. The receiver requests each batch from the subcore. For each batch the subcore sends sequence numbers 0 and 1 over one raw queue. The receiver sleeps on a FreeRTOS notification when the ring is empty, reads each sample and returns its buffer. Both profiles run the same producer, receiver and two batches.

With ESP-IDF exported, set `TARGET` and `PORT` for your board and run these commands from this directory.

```sh
idf.py set-target "$TARGET"
idf.py -p "$PORT" build flash monitor
```

## Reload the producer

Use a separate build directory to enable reload.

```sh
idf.py -B build/reload -DIDF_TARGET="$TARGET" -DSDKCONFIG="$PWD/build/reload/sdkconfig" -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.reload" build
idf.py -B build/reload -p "$PORT" flash monitor
```

The default profile runs both batches on the first boot. In the reload profile, the supervisor closes the local link after the first batch, wakes the receiver and stops the subcore. On its next read the receiver sees `ESP_AMP_ERR_LINK_DOWN`, acknowledges that it has finished using the ring and waits for new work. Once the subcore has stopped and the receiver has acknowledged, the supervisor resets the ring and its local cursors, then starts the same image. After producer readiness, the same receiver handles the second batch. Both batches print samples 0 and 1.

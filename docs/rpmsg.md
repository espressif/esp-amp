# RPMsg (Transport Layer)

## Overview

This layer provides **bidirectional end-to-end** communication and data exchange support in the framework. It features high efficiency and low memory footprint, which is able to multiplex the queue layer for various upper-level applications.

The RPMsg (Remote Processor Messaging) protocol is a critical component in modern embedded systems, particularly in multi-processor or multi-core architectures. It facilitates efficient inter-processor communication (IPC) by providing a standardized, low-overhead mechanism for message exchange between processors.

ESP-AMP's RPMsg implementation provides a communication framework supporting both FreeRTOS and bare-metal environments, which can be used to exchange data easily and efficiently between different cores.

## Design

One or more ESP-AMP RPMsg devices can be created on one core and communicate with its remote peer on another core. This core-to-core bidirectional communication relies on two virtqueues acting as TX and RX channels respectively. Multiple endpoints are allowed to create on top of each RPMsg devices, and any two endpoints across cores can pair into source and destination endpoints for data exchange. Endpoints share the same underlying virtqueues with other endpoints to communicate with their destinations on remote core, effectively multiplexing the virtqueues.

### Concept of Endpoint

Recall that in `TCP/IP`, multiple clients and servers can bind to different `port` number on one device and communicate with their destinations on another device. A linked pair of client and server form a pair of source and destination endpoints. Each endpoint is defined by a combination of an IP address and a port number. When a device receives an incoming packet from a source endpoint on the remote device, it will dispatch the packet to the corresponding destination endpoint based on the destined `port` number specified in the packet header.

Similar to `TCP/IP` communication, RPMsg also has concepts of device (processor) and endpoint (endpoint id). When an RPMsg source endpoint sends data from the local core to its destination endpoint on the remote core, the destined endpoint id must be specified to ensure that the message will go into the other core's corresponding endpoint and processed by its callback function.

### Workflow and Data Sending

#### 1. Send data with copy

Use `esp_amp_rpmsg_send()` for ordinary application messages. Prepare the message in task-owned memory and pass it to the send call, as with a conventional UDP socket. A task paused while preparing its data holds no shared TX slot.

#### 2. Send data without copy

When in-place construction matters, reserve a writable payload with `esp_amp_rpmsg_alloc_tx_buffer()`, fill it and publish it with `esp_amp_rpmsg_send_nocopy()`. Successful publication ends the sender's access to that payload.

```mermaid
sequenceDiagram
    participant S as Sender
    participant Q as Shared queue
    participant R as Receiver
    alt Copy-send
        S->>Q: esp_amp_rpmsg_send (copy and publish)
    else Zero-copy send
        S->>Q: esp_amp_rpmsg_alloc_tx_buffer
        Q-->>S: Writable TX payload
        S->>S: Fill payload
        S->>Q: esp_amp_rpmsg_send_nocopy (publish)
    end
    Q-->>R: Endpoint callback receives RX payload
    R->>Q: esp_amp_rpmsg_release_rx_buffer after last read
```

## Usage

The usage of APIs is nearly the same between main-core and sub-core.

### Initialization

Both cores follow the same sequence. Initialize a queue pair with two distinct SysInfo IDs and the same interrupt ID on each core. The maincore creates the rings and specifies their size. The subcore looks them up. Then bind a zero-initialized local RPMsg device to the pair. Both objects must outlive the endpoints.

```c
static esp_amp_queue_pair_t pair;
static esp_amp_rpmsg_dev_t dev;

const esp_amp_queue_pair_config_t config = {
    .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB,
    .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
    .intr_id = SW_INTR_RESERVED_ID_RPMSG,
    .notify = true,
#if IS_MAIN_CORE
    .queue_len = 8, .item_size = 64,
#endif
};
ESP_ERROR_CHECK(esp_amp_queue_pair_init(&pair, &config));
ESP_ERROR_CHECK(esp_amp_rpmsg_init(&dev, &pair));
```

Use your own direction IDs for another instance. With reload support enabled, set `.reloadable = true` in the queue configuration for a pair that needs a peer handshake and ring rebuild. The maincore can send on the new ring before the subcore starts. A successful send means the message is in the ring. To receive early messages, the subcore creates the destination endpoint before polling or enabling RX interrupts. For a one-shot pair, leave the field zero. In both cases RPMsg starts in polling mode. For interrupt-driven RX, the peer sets `.notify = true` and the receiver calls `esp_amp_rpmsg_intr_enable(&dev)`. Enabling RX also delivers packets already queued. Register endpoints for unsolicited traffic before enabling delivery. A request client can join later by creating its endpoint before sending its first request. RPMsg drops incoming packets whose destination has no endpoint.

The one-shot shortcuts `esp_amp_rpmsg_main_init(dev, queue_len, item_size, notify)` and `esp_amp_rpmsg_sub_init(dev, notify)` initialize both layers using the reserved IDs. The `notify` argument controls whether a send interrupts the peer. Local RX follows the same polling or interrupt sequence described above.

### Endpoint Creation and Deletion

Endpoint can be dynamically created/deleted/rebound on the specific core.

```c
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_create_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr, esp_amp_ept_cb_t ept_rx_cb, void* ept_rx_cb_data, esp_amp_rpmsg_ept_t* ept_ctx);
```

Create an endpoint with specific `ept_addr` and callback function(`ept_rx_cb`). `ept_rx_cb_data` will be passed to the callback function every time the function is invoked. `ept_ctx` is a pointer pointing to the pre-allocated buffer to store the endpoint data structure. It must be statically or dynamically allocated before this API is called. Return value is the same pointer as `ept_ctx` if successful. Otherwise, `NULL` will be returned.

```c
int (*esp_amp_ept_cb_t)(void* msg_data, uint16_t data_len, uint16_t src_addr, void* rx_cb_data)
```

Prototype of callback function `ept_rx_cb_data`, where `msg_data` is a pointer pointing to the rpmsg buffer which contains the received message. `data_len` is the length of the message. `src_addr` is the endpoint address of the sender. `rx_cb_data` is a data pointer saved in endpoint's data structure which can provide extra data/information in case it is necessary, and will be passed to the callback function every time the function is invoked.

**Note**: the endpoint's callback function runs in `ISR context` if inter-core interrupts configured by ESP-AMP framework are enabled for `rpmsg` on the specific core. Consequently, only those ISR-safe APIs can be invoked inside the callback function, and any blocking or time-consuming things should be avoided.

```c
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_delete_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr);
```

Deletion unlinks the endpoint and returns its storage, or returns `NULL` if the address was absent. Keep the storage and callback data (for example, a task inbox) alive until any callback already in progress has finished. With a separate polling task, take the same mutex around `esp_amp_rpmsg_poll()` and endpoint changes. Once deletion returns under that mutex, the owner can release its endpoint and inbox. [Dynamic client example](../examples/rpmsg_send_recv/maincore/main/app_main.c)

```c
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_rebind_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr, esp_amp_ept_cb_t ept_rx_cb, void* ept_rx_cb_data);
```

Rebind an existing endpoint(specified using `ept_addr`) to different callback function(`ept_rx_cb`) and `ept_rx_cb_data`. This API will return `NULL` if the endpoint with corresponding `ept_addr` doesn't exist. If successful, the pointer to the modified endpoint data structure will be returned.

```c
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_search_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr);
```

Search for an endpoint specified with `ept_addr`. This API will return `NULL` if the endpoint with corresponding `ept_addr` doesn't exist. If successful, the pointer to the endpoint will be returned.

### Send Data

For a copy-send, pass application data directly to `esp_amp_rpmsg_send()`. To construct a message in place, borrow a TX buffer, fill it, then publish it with `esp_amp_rpmsg_send_nocopy()`. A successful send ends the local borrow.

```c
void *payload;
esp_err_t err = esp_amp_rpmsg_alloc_tx_buffer(dev, sizeof(request_t), &payload);
if (err != ESP_OK) {
    return err;
}
request_t *request = payload;
request->value = value;
err = esp_amp_rpmsg_send_nocopy(dev, endpoint, destination, payload, sizeof(*request));
if (err == ESP_AMP_ERR_LINK_DOWN) {
    esp_amp_rpmsg_release_tx_buffer(dev, payload);
}
return err;
```

If allocation returns `ESP_ERR_NOT_FOUND`, the ring has no free TX slot. If it returns `ESP_AMP_ERR_LINK_DOWN`, the managed link has closed. In either case the output pointer is NULL. Use `esp_amp_rpmsg_get_max_size()` for the largest supported payload.

### Receive and consume data

The endpoint callback receives a borrowed RX payload. The callback may consume it directly or pass it to a task. The last reader calls `esp_amp_rpmsg_release_rx_buffer(dev, payload)` exactly once, including after link down.

### Returning a TX buffer after close

On an open queue, a sender that decides not to publish a borrowed buffer can return it directly with `esp_amp_rpmsg_release_tx_buffer(&dev, payload)` in either build profile. On a managed queue, closing the link rejects a zero-copy send with `ESP_AMP_ERR_LINK_DOWN` before publication. Finish writing and call `esp_amp_rpmsg_release_tx_buffer(&dev, payload)` exactly once to return that unpublished buffer. A task that receives a shutdown notification before sending can return its buffer directly after close. Where a TX notification fails after publication, ownership has already transferred. Never release a published buffer.

For example, a maincore sampling task can be paused halfway through writing a payload while its supervisor stops the subcore for OTA. The pointer stays valid. Even with every endpoint removed, RPMsg deinit returns `ESP_ERR_NOT_FINISHED` until the task returns the payload. Retry teardown after release. If the task hangs indefinitely, the same shared storage stays unavailable. A timeout may trigger application recovery, but cannot revoke the pointer. Complete any DMA that uses a payload before releasing it.

## Application Examples

* [rpmsg_send_recv](../examples/rpmsg_send_recv/): demonstrates how maincore and subcore send data to each other using rpmsg.

### Rebuilding a local RPMsg device

Use `esp_amp_rpmsg_init(&dev, &queues)` on either core with an initialized queue pair and a zero-initialized device. Create endpoints, then call `esp_amp_rpmsg_intr_enable(&dev)` for interrupt-driven reception or use `esp_amp_rpmsg_poll(&dev)`. For a local rebuild, finish local sends, polling and borrowed buffers, remove endpoints, then call `esp_amp_rpmsg_deinit(&dev)`. Initialize the device again on the same pair and recreate its endpoints. Queued packets and ring positions survive. Applications that reuse an endpoint address must decide whether outstanding replies still belong to it.

### Reloading the subcore

For a pair initialized with `.reloadable = true`, on planned stop or reported panic call `esp_amp_queue_pair_close(&queues)` and wake application waiters. TX allocation, copy-send, zero-copy submit and poll then return `ESP_AMP_ERR_LINK_DOWN`. Return each borrowed RX payload with `esp_amp_rpmsg_release_rx_buffer()` and each unpublished TX payload with `esp_amp_rpmsg_release_tx_buffer()`. After users have finished and endpoints have been deleted, deinitialize RPMsg, then deinitialize the queue pair. For OTA or panic recovery, confirmed hardware stop ends subcore CPU access to the old rings. Local borrows still have to be returned. The subcore initializes its pair after it starts. The pair's ready callback confirms peer attachment for this generation. A service can announce readiness after it creates its endpoints. If a failed boot can leave a pending application ready event, check a service generation before resuming requests. [Queue pair lifecycle](queue.md#rebuilding-a-queue-pair) · [Dynamic client example](../examples/rpmsg_send_recv/maincore/main/app_main.c)

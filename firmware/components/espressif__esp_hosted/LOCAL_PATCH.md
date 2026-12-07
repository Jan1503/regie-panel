# Local copy of espressif/esp_hosted (2.12.13)

This copy replaces the managed component (project components win over managed_components).
One change, in `host/drivers/transport/sdio/sdio_drv.c`, `sdio_rx_get_buffer()`: when the RX stream buffer
(up to ~30 KB, it grows with the slave's bursts) cannot be had in internal RAM, it is taken from PSRAM
(DMA-capable, 64-byte aligned) instead of dropping the read. A dropped read left the link to the C5 hung:
RPC timeouts, no new connections, until a restart. `slave/` and `examples/` are left out.

When updating esp_hosted: copy the new version here and apply the change again, or delete this folder.

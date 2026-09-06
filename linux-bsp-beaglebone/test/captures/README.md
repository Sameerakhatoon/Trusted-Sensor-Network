# Capture plans (T-LA, pending hardware)

Each capture is planned now; the `.sr` files and annotated screenshots are
committed here when the bench exists. Analyzer: 8-channel, sigrok/PulseView.

| ID | Channels | Sample rate | Trigger | Decoder | Must show |
|---|---|---|---|---|---|
| T-LA-01 | CH0 P9.26 dcan1_tx, CH1 P9.24 dcan1_rx (TTL side of the SN65HVD230) | 8 MHz or more | CH1 falling (start of frame) | CAN, 500 kbit/s, sample point 87.5 % | an 11-bit frame from node 1 (0x201), stuff bits, CRC and the gateway's ACK bit dominant on CH0 |
| T-LA-02 | CH2 P9.19 i2c2_scl, CH3 P9.20 i2c2_sda; scope probe on SCL | 4 MHz (LA), 100 MS/s (scope) | SDA falling while SCL high | I2C | the SMUX RAM write (20 bytes from 0x00), CFG6 = 0x10, then the 13-byte burst read from 0x94; SCL rise time (30 % to 70 %) at or under 300 ns at 400 kHz |
| T-LA-03 | scope CH1 CANH, CH2 CANL, math CH1-CH2 | 100 MS/s | CANH rising | none | recessive about 0 V differential, dominant about 2 V, no ringing past one tq (125 ns) with 120 ohm at both ends |
| T-LA-04 | CH1 dcan1_rx during an update | 8 MHz | first frame 0x7E0 with PCI 0x1x | CAN plus ISO-TP | first frame, the node's flow control (BS 8, STmin 1 ms), consecutive frames at least 1 ms apart, 0xCC padding |
| T-LA-05 | CH4 node trace GPIO, CH5 P8.14 gw trace pin | 1 MHz | CH4 rising | none | CAN end-to-end latency over 10,000 frames, stock and RT kernels; histogram exported to docs/results/latency.md. Stage 3: needs gatewayd to drive P8.14, which it does not in stage 2 |

Bench photos to take are listed in spec section 4.4; they go to
`docs/hw/photos/` with one caption file each.

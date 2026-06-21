Project to integrate midi control surfaces to home-assistant to control stuff.

The plan is to use a midi device (Behringer BFC2000) with a esphome microcontroller (Seeed Studio esp32c6) with https://github.com/muxa/esphome-midi/ for the integration.

to compile:
```
uv run esphome compile midi2.yaml
```

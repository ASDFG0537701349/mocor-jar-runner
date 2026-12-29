# Scenario files

YAML or JSON, in `<project>/tests/`. A fresh RMS store per scenario unless `--data DIR` is given.

```yaml
name: menu
resolution: 176x208          # default: what the JAR declares, else 240x320 (reported as assumed)
settings: {boot_wait_ms: 4000, step_timeout_ms: 15000, block_network: true}
ignore_regions: [[0, 0, 240, 20]]   # x, y, w, h: clocks, animations
steps:
  - launch:
  - screenshot: initial
  - key: DOWN
  - expect_change:            # FAIL if the screen is identical to the last checkpoint
  - keys: [DOWN, OK]
  - long_key: {key: "5", ms: 1000}
  - wait: 500
  - wait_change: 3000         # wait up to 3 s for a change, FAIL if none
  - expect_same:
  - restart:
  - expect_terminated:        # after choosing the app's Exit
  - stop:
```

Automatic results: FAIL for a hang, an unexpected exit, a load failure or an exception in the emulator log;
WARNING for a single-colour screen or (with tesseract) "Exception"/"Error" drawn on screen.

Visual thresholds are in `config/defaults.yaml`. Screenshots and their JSON sidecars go to
`screenshots/{baseline,current,failures,diff}/<scenario>/`. `baseline` is the "before", `current` the "after";
`diff` holds the difference map, overlay and side-by-side image.

The line-based form for `j2me-master run app.jar --script file` is: `launch`, `wait 1000`,
`key DOWN [hold_ms]`, `screenshot name`, `status`, `restart`, `stop`.

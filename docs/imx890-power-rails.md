# IMX890 on SM8550: two supplies the driver never enabled

2026-12-08. OnePlus 11 (`salami`, SM8550), mainline Linux 7.3-rc5 running from
slot B, kernel build `#259`. This is a device-tree defect: the sensor driver
and the CAMSS C-PHY code were not changed for it.

## Symptom

- `imx890` probe failed to find the sensor: I2C transfer timeout (`ret=-110`)
  at address 0x1a, and also at 0x10 when the probe address was overridden.
  (Measured on 2026-12-08; raw capture not retained. The command and result are
  in the project log.)
- When a later image did detect the sensor, frames from `/dev/video6` were a
  constant `0x347` pattern (md5 `258102f5` for every capture), independent of
  exposure and of the vendor init module.
- Every CSIPHY2 dump read `csiphy2 3ph status0: 00000000 00000000 00000000`;
  the C-PHY link never locked.

## Cause

The sensor node did not match what the driver asks for. Two things were wrong.

**Supply property names.** `imx890.c` requests six supplies by name through
`devm_regulator_bulk_get()`: `cam_vana`, `cam_v_custom1`, `cam_vdig`,
`cam_vio`, `cam_vaf`, `cam_v_custom2`. The node declared `avdd-supply`,
`dvdd-supply`, `dovdd-supply` and `vaf-supply`; the driver never reads those
names. The regulator core does not fail in that case: it warns
`supply %s not found, using dummy regulator` (`drivers/regulator/core.c`) and
returns a dummy regulator. The probe therefore succeeds with every rail
switched off, and the failure surfaces later as an I2C timeout. That is why the
first symptom points at I2C and at the PHY, not at the regulators.

**I2C address.** The node used `reg = <0x1a>`. The vendor device tree for this
module uses 0x10, and the sensor answers at 0x10. The address change alone was
not isolated in a separate test; it was applied together with the first four
supply names.

## Fix, in two steps

Step 1: node moved to `sensor@10` and four matching supply names
(`cam_vana`, `cam_vdig`, `cam_vio`, `cam_vaf`). The sensor now answered at
`0-0010`: `detect directo: ret=2 val=0x0890`. Frames were still constant and
3ph status was still zero. The device tree of that image declared four of the
six supplies, so `cam_v_custom1` and `cam_v_custom2` were still dummy
regulators. An earlier internal note claimed all six rails were live at this
point; decompiling the DTB of that image showed four, and that note was wrong.

Step 2: the last two supplies. Both LDOs already existed in the port device
tree and had no consumer: `regulators-7` (PM8010, `qcom,pmic-id = "m"`),
`ldo5` = `vreg_l5m_1p8` at 1.8 V and `ldo4` = `vreg_l4m_2p8` at 2.8 V. The
mapping was checked by resolving each phandle in the vendor DTB, not by
trusting the regulator name.

Resulting node: `evidence/imx890-02-dts-after.dts`. The normalised DTB diff
against the four-supply DTB is 21 output lines with four additions: the
two supply properties and the two phandles they reference. The rest is the
uniform phandle renumbering caused by any new reference; no node is added or
removed. See `evidence/imx890-03-dtb-normalized-diff.txt`.

## Regulator map (verified against the vendor DTB)

| driver supply | DT node | regulator | voltage |
|---|---|---|---|
| `cam_vana` | `regulators-7/ldo3` | `vreg_l3m_2p8` | 2.8 V |
| `cam_v_custom1` | `regulators-7/ldo5` | `vreg_l5m_1p8` | 1.8 V |
| `cam_vdig` | `regulators-7/ldo1` | `vreg_l1m_1p104` | 1.104 V |
| `cam_vio` | `regulators-6/ldo5` | `vreg_l5n_1p8` | 1.8 V |
| `cam_vaf` | `regulators-7/ldo6` | `vreg_l6m_2p8` | 2.8 V |
| `cam_v_custom2` | `regulators-7/ldo4` | `vreg_l4m_2p8` | 2.8 V |

## Result in the device

Boot id `5d48763e-c2f6-465e-bafd-34c34c6b07d8`, live device tree sha256
`90a5bbdf...` (134,958 bytes), kernel `#259`, module set from the port.

- Probe: six rails listed with `enable=0` (`regulator_enable()` return value),
  then `detect directo: ret=2 val=0x0890` at `0-0010`.
- No `using dummy` line belongs to the IMX890: `dmesg | grep -ci 'using dummy'`
  is 5, and all five are other devices (PCIe x2, GPU x2, va_macro x1).
- Link: `csid2 C-PHY rx_cfg0=0x01302102`; `cphy v212: phy=2 rate=1500 mbps
  lane_en=0x2a`; `csiphy2 3ph status0: 00000006 00000006 00000006`;
  `irq_count=3764` in the first 10-frame capture (a cumulative interrupt
  counter: it read 1,481,461 later in the same boot).
- Frames: 15,728,640 bytes each (4096x3072 RAW10). Exposure changed mid-stream:

| exposure | frame md5 | p99.9 (of 1023) | saturated |
|---|---|---|---|
| 8 | `ba200aaf3ad65f3f602b43325d5fe18b` | 66.4 | 0.000 % |
| 100 | `f6da31e4311d439a84a9f90792822f81` | 75.6 | 0.001 % |
| 3400 | `29027af54d80baa7aeb5456d9728396c` | 457.8 | 0.019 % |

The torch was on for these captures; without it the test scene was dark. Before
and after frames differ, and consecutive captures of the same scene correlate
about 0.95, so the content is a scene and not noise.

## Control that must be set with the stream open

Exposure and gain written before `STREAMON` are overwritten by the mode table
(the driver applies the control before `mode_select`, and the mode table
rewrites those registers). In that path exposure 100 and 3400 both read a p99.9
of about 72. The numbers above were set with the stream already open. In C-PHY,
`lane0..3 status` reading zero is expected and is not a failure indicator;
`3ph status0` and `irq_count` are the usable ones.

## Not changed

`lane_assign 0x210`, `lane_en 0x2a`, the 69-register 3-phase table, datarate,
reset sequence and the vendor init module (774 writes, kept disabled) were not
touched. Slot A, the bootloader and every other partition were not touched;
the image was flashed to slot B only.

## Limits

- One board and one camera module; no second unit was available to check that
  the same rail map holds for another build.
- Image quality (colour, noise, shading) was not assessed. The result is that
  frames are real and respond to light and exposure, not that they are good.
- The constant-frame failure state was measured on 2026-12-08 but its raw
  capture is not retained here. The before/after device-tree nodes and the
  after measurements are.

## Reproduce

Kernel tree: Linux v7.3-rc5 with the OnePlus 11 port. Replace the IMX890 node
in `arch/arm64/boot/dts/qcom/sm8550-oneplus-salami.dts` with the one from
`evidence/imx890-02-dts-after.dts`, run `make ARCH=arm64 LLVM=1 dtbs`, repack
the boot image and flash it to slot B only. Expect a device tree sha256 of
`90a5bbdf...` and the six rail lines. If the sensor is detected but 3ph status
stays zero, check that `cam_v_custom1` and `cam_v_custom2` resolve to live
regulator nodes rather than dummy ones.

## Files

`evidence/imx890-01` to `08` and `evidence/device-state.txt`. This repository
is GPL-2.0-only; see [`../LICENSE`](../LICENSE).

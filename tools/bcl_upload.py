#!/usr/bin/env python3
"""Upload BCL (B-Control Language) to a BCF2000 over ALSA rawmidi via `amidi`.

Each BCL line is wrapped in a Behringer SysEx frame
  F0 00 20 32 <devid> <model> 20 <idxMSB> <idxLSB> <ascii...> F7
and sent in sequence (index from 0). After each line the BC replies with a
BCL Reply (command 0x21) carrying an error code (0 = OK); we send+listen in one
amidi invocation and verify the ACK.

Usage:
  bcl_upload.py <port> < bcl_text_file
  bcl_upload.py <port> --scheme                 # built-in two-preset layout
  bcl_upload.py <port> --scheme --print         # show it without uploading
"""
import argparse
import subprocess
import sys
import time

DEV_ID = 0x7F  # wildcard device id (BC responds to it)
MODEL = 0x14   # BCF2000
CMD_BCL = 0x20
CMD_REPLY = 0x21


def frame(idx: int, text: str) -> list[int]:
    b = [0xF0, 0x00, 0x20, 0x32, DEV_ID, MODEL, CMD_BCL,
         (idx >> 7) & 0x7F, idx & 0x7F]
    b += [ord(c) for c in text]
    b.append(0xF7)
    return b


def parse_reply(dump: str):
    """Return (index, error_code) from an amidi -d dump containing a 0x21 reply, or None."""
    toks = dump.replace("\n", " ").split()
    try:
        bs = [int(t, 16) for t in toks]
    except ValueError:
        return None
    # scan for F0 00 20 32 .. .. 21 iMSB iLSB err F7
    for i in range(len(bs) - 10):
        if bs[i:i + 4] == [0xF0, 0x00, 0x20, 0x32] and bs[i + 6] == CMD_REPLY:
            idx = (bs[i + 7] << 7) | bs[i + 8]
            err = bs[i + 9]
            return idx, err
    return None


def send_line(port: str, idx: int, text: str, timeout: float = 0.4):
    msg = frame(idx, text)
    hexs = " ".join(f"{x:02X}" for x in msg)
    res = subprocess.run(
        ["amidi", "-p", port, "-S", hexs, "-d", "-t", str(timeout)],
        capture_output=True, text=True, timeout=timeout + 3,
    )
    return parse_reply(res.stdout)


def upload(port: str, lines: list[str]):
    ok = True
    for idx, line in enumerate(lines):
        line = line.rstrip("\n")
        if not line.strip():
            continue
        rep = send_line(port, idx, line)
        if rep is None:
            print(f"[{idx:3}] {line:40}  NO ACK")
            ok = False
        else:
            ridx, err = rep
            status = "OK" if err == 0 else f"ERROR {err}"
            mark = "" if err == 0 else "  <<<<"
            print(f"[{idx:3}] {line:40}  ack idx={ridx} {status}{mark}")
            if err != 0:
                ok = False
        time.sleep(0.02)
    print("=== DONE: all lines accepted ===" if ok else "=== FAILED: see errors above ===")
    return ok


def _button(lines: list[str], ch: int, button: int, cc: int, latching: bool):
    mode = "toggleon" if latching else "toggleoff"
    lines += [f"$button {button}", f"  .easypar CC {ch} {cc} 127 0 {mode}", "  .default 0"]


def preset_bcl(slot: int, ch: int, name: str, momentary_keys: bool) -> list[str]:
    """One self-contained memory preset, ending in the $store that saves it.

    Faders 1-8            -> CC 1-8    (absolute, motor on)
    Encoders 1-8          -> CC 11-18  (absolute; .egroups 1 = no layers)
    Encoder pushes 1-8    -> CC 51-58  (toggleon)
    Button rows 1+2       -> CC 91-106 (toggleon, or toggleoff when
                             momentary_keys: 127 on press, 0 on release)
    Bottom-right cluster  -> CC 107-110 (toggleon)
    ENCODER GROUPS keys   -> CC 111-114 (toggleon; freed as buttons 57-60 by
                             .egroups 1 -- see B-Control MIDI Impl. 1.2.9 §13.4)

    `.request on` plus the `.tx` make the preset announce itself (CC 118 on
    channel 16, value = preset number) whenever it is selected (§13.3/§19.3).
    Every block repeats all of this: a $preset statement resets all preset
    settings, so nothing carries over from an earlier block (§11.2).

    .init clears every element first, so the old group 2-4 virtual encoders
    (CC 21-48) and pushes (CC 61-88) are gone after upload.
    """
    lines = ["$preset", f"  .name '{name}'", "  .snapshot off", "  .request on",
             "  .egroups 1", f"  .tx $BF $76 ${slot:02X}", "  .init"]
    for n in range(1, 9):
        lines += [f"$fader {n}", f"  .easypar CC {ch} {n} 0 127 absolute", "  .motor on"]
    for n in range(1, 9):
        lines += [f"$encoder {n}", f"  .easypar CC {ch} {10 + n} 0 127 absolute", "  .showvalue on", "  .mode bar/off"]
    for n in range(1, 9):  # push encoders (single group) -> CC 51-58
        _button(lines, ch, n, 50 + n, True)
    for N in range(33, 49):  # button rows 1+2 -> CC 91-106
        _button(lines, ch, N, 58 + N, not momentary_keys)
    for N in range(49, 53):  # bottom-right cluster -> CC 107-110
        _button(lines, ch, N, 58 + N, True)
    for N in range(57, 61):  # freed ENCODER GROUPS keys -> CC 111-114
        _button(lines, ch, N, 54 + N, True)
    # Save the temporary preset as a memory preset; unsaved edits are lost
    # when the BCF2000 is switched off.
    lines.append(f"$store {slot}")
    return lines


def scheme_bcl(startup: str = "last") -> list[str]:
    """The two HA layouts, mirroring the firmware's bcl_layout.h.

    P1 'HA Ctrl' on MIDI channel 1 -- every key latching (toggleon).
    P2 'Lights'  on MIDI channel 2 -- same elements, but the two key rows are
       momentary (toggleoff), so they drive actions rather than states.

    `startup` is the power-on preset: "last" (whichever was active at
    switch-off) or a memory preset number. The chain ends on that preset, or
    on P1 for "last", so the surface announces where it ended up.
    """
    recall = int(startup) if startup != "last" else 1
    lines = ["$rev F1"]
    lines += preset_bcl(1, 1, "HA Ctrl", momentary_keys=False)
    lines += preset_bcl(2, 2, "Lights", momentary_keys=True)
    lines += ["$global", f"  .startup {startup}", f"$recall {recall}", "$end"]
    return lines


def startup_argument(value: str) -> str:
    if value == "last":
        return value
    preset = int(value)
    if not 1 <= preset <= 32:
        raise argparse.ArgumentTypeError("startup must be 'last' or 1..32")
    return str(preset)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Upload BCL to a BCF2000 over ALSA rawmidi via amidi.",
    )
    parser.add_argument("port", nargs="?", default="hw:5,0,0",
                        help="ALSA rawmidi port (default: hw:5,0,0)")
    parser.add_argument("--scheme", action="store_true",
                        help="use the built-in two-preset layout instead of stdin")
    parser.add_argument("--startup", type=startup_argument, default="last",
                        help="--scheme power-on preset: 'last' (default) or 1..32")
    parser.add_argument("--print", dest="print_only", action="store_true",
                        help="print the BCL and exit without uploading")
    args = parser.parse_args()

    bcl = scheme_bcl(args.startup) if args.scheme else [ln.rstrip("\n") for ln in sys.stdin]
    print("\n".join(bcl))
    if args.print_only:
        return 0
    print("--- uploading ---")
    return 0 if upload(args.port, bcl) else 1


if __name__ == "__main__":
    sys.exit(main())

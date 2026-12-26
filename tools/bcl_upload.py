#!/usr/bin/env python3
"""Upload BCL (B-Control Language) to a BCF2000 over ALSA rawmidi via `amidi`.

Each BCL line is wrapped in a Behringer SysEx frame
  F0 00 20 32 <devid> <model> 20 <idxMSB> <idxLSB> <ascii...> F7
and sent in sequence (index from 0). After each line the BC replies with a
BCL Reply (command 0x21) carrying an error code (0 = OK); we send+listen in one
amidi invocation and verify the ACK.

Usage:
  bcl_upload.py <port> < bcl_text_file
  bcl_upload.py <port> --self-test-faders
"""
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


def scheme_bcl() -> list[str]:
    """HA control layout, one preset, channel 1, single encoder group.

    Faders 1-8            -> CC 1-8    (absolute, motor on)
    Encoders 1-8          -> CC 11-18  (absolute; .egroups 1 = no layers)
    Encoder pushes 1-8    -> CC 51-58  (toggleon)
    Button rows 1+2       -> CC 91-106 (toggleon)
    Bottom-right cluster  -> CC 107-110 (toggleon)
    ENCODER GROUPS keys   -> CC 111-114 (toggleon; freed as buttons 57-60 by
                             .egroups 1 -- see B-Control MIDI Impl. 1.2.9 §13.4)

    .init clears every element first, so the old group 2-4 virtual encoders
    (CC 21-48) and pushes (CC 61-88) are gone after upload.
    """
    ch = 1
    lines = ["$rev F1", "$preset", "  .name 'HA Ctrl'", "  .snapshot off",
             "  .egroups 1", "  .init"]
    for n in range(1, 9):
        lines += [f"$fader {n}", f"  .easypar CC {ch} {n} 0 127 absolute", "  .motor on"]
    for n in range(1, 9):
        lines += [f"$encoder {n}", f"  .easypar CC {ch} {10 + n} 0 127 absolute", "  .showvalue on", "  .mode bar/off"]
    for n in range(1, 9):  # push encoders (single group) -> CC 51-58
        lines += [f"$button {n}", f"  .easypar CC {ch} {50 + n} 127 0 toggleon", "  .default 0"]
    for N in range(33, 53):  # button rows 1+2 (33-48) + bottom-right cluster (49-52) -> CC 91-110
        lines += [f"$button {N}", f"  .easypar CC {ch} {58 + N} 127 0 toggleon", "  .default 0"]
    for i, N in enumerate(range(57, 61)):  # freed ENCODER GROUPS keys -> CC 111-114
        lines += [f"$button {N}", f"  .easypar CC {ch} {111 + i} 127 0 toggleon", "  .default 0"]
    # Save the temporary preset as memory preset 1; unsaved edits are lost
    # when the BCF2000 is switched off.
    lines += ["$store 1", "$end"]
    return lines


if __name__ == "__main__":
    port = sys.argv[1] if len(sys.argv) > 1 else "hw:5,0,0"
    if len(sys.argv) > 2 and sys.argv[2] == "--scheme":
        bcl = scheme_bcl()
    else:
        bcl = [ln.rstrip("\n") for ln in sys.stdin]
    print("\n".join(bcl))
    print("--- uploading ---")
    sys.exit(0 if upload(port, bcl) else 1)

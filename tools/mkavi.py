#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""mkavi.py - pack JPEG frames into AVI MJPEG and optionally mux PCM (audio).

Usage:
  mkavi.py output.avi fps a.jpg [b.jpg ...] [options]

Options:
  --audio FILE       WAV (RIFF) or interleaved raw S16_LE PCM.
  --rate N           raw PCM sample rate (default 48000).
  --channels N       raw PCM channels (default 2).
  --audio-offset MS  audio delay relative to video in ms. Positive: audio
                     starts MS later (silence is prepended). Negative: the
                     beginning of the audio is trimmed.
  --no-index         do not write idx1 (debugging only).

Without --audio it produces a single-track AVI MJPEG, in the same format as the
previous version (compatible with the already validated files).

No external dependencies: stdlib only. Intended for the phone, which has no
ffmpeg; on the host it serves for testing (ffprobe/mpv open it the same way).
"""
import struct
import sys

AVIF_HASINDEX = 0x10
AVIF_ISINTERLEAVED = 0x100
AVIIF_KEYFRAME = 0x10
FCC_MJPG = struct.unpack("<I", b"MJPG")[0]


def chunk(tag, data):
    """RIFF chunk: fourcc + size + data + pad to even length."""
    out = tag + struct.pack("<I", len(data)) + data
    if len(data) % 2:
        out += b"\x00"
    return out


def lst(kind, payload):
    """LIST with a type fourcc ('hdrl', 'movi', 'strl')."""
    return b"LIST" + struct.pack("<I", 4 + len(payload)) + kind + payload


def jpeg_dims(data):
    """Return (width, height) by reading the JPEG SOF marker."""
    i = 2
    while i + 3 < len(data):
        if data[i] != 0xFF:
            i += 1
            continue
        m = data[i + 1]
        if m in (0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7,
                 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF):
            h, w = struct.unpack(">HH", data[i + 5:i + 9])
            return w, h
        if m in (0xD8, 0xD9) or 0xD0 <= m <= 0xD7:
            i += 2
            continue
        ln = struct.unpack(">H", data[i + 2:i + 4])[0]
        i += 2 + ln
    raise ValueError("JPEG without SOF")


def leer_wav(ruta):
    """Return (pcm, rate, channels, bits) from an integer PCM WAV."""
    d = open(ruta, "rb").read()
    if len(d) < 12 or d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        raise ValueError("not a RIFF WAV")
    i = 12
    fmt = None
    pcm = None
    while i + 8 <= len(d):
        tag = d[i:i + 4]
        n = struct.unpack("<I", d[i + 4:i + 8])[0]
        body = d[i + 8:i + 8 + n]
        if tag == b"fmt ":
            fmt = body
        elif tag == b"data":
            pcm = body
        i += 8 + n + (n % 2)
    if fmt is None or pcm is None:
        raise ValueError("WAV without fmt/data")
    tag, canales, rate = struct.unpack("<HHI", fmt[:8])
    bits = struct.unpack("<H", fmt[14:16])[0]
    if tag != 1 or bits != 16:
        raise ValueError("only PCM S16_LE WAV (tag=%d bits=%d)" % (tag, bits))
    return pcm, rate, canales, bits


def leer_pcm_crudo(ruta, rate, canales):
    return open(ruta, "rb").read(), rate, canales, 16


def recortar_y_encuadrar(audio, rate, canales, n_frames, fps, offset_ms):
    """Fit the PCM to the video duration (trim or pad with silence).

    Audio is modelled per video block: block i holds samples
    [round(i*rate/fps), round((i+1)*rate/fps)). That way the last block and
    rounding do not misalign the total. offset_ms shifts the audio.
    """
    bloque = canales * 2
    total = sum(round((i + 1) * rate / fps) - round(i * rate / fps)
                for i in range(n_frames))
    total *= bloque
    # Silence for a positive offset / trim when negative.
    desp = int(round(offset_ms * rate / 1000.0)) * bloque
    if desp > 0:
        audio = b"\x00" * desp + audio
    elif desp < 0:
        audio = audio[-desp:]
    if len(audio) < total:
        audio = audio + b"\x00" * (total - len(audio))
    elif len(audio) > total:
        audio = audio[:total]
    bloques = []
    for i in range(n_frames):
        a = round(i * rate / fps)
        b = round((i + 1) * rate / fps)
        bloques.append(audio[a * bloque:b * bloque])
    return bloques, total // bloque


def main(argv):
    args = argv[1:]
    audio_in = None
    rate = 48000
    canales = 2
    offset_ms = 0
    con_indice = True
    pos = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--audio" and i + 1 < len(args):
            audio_in = args[i + 1]
            i += 2
        elif a == "--rate" and i + 1 < len(args):
            rate = int(args[i + 1])
            i += 2
        elif a == "--channels" and i + 1 < len(args):
            canales = int(args[i + 1])
            i += 2
        elif a == "--audio-offset" and i + 1 < len(args):
            offset_ms = int(args[i + 1])
            i += 2
        elif a == "--no-index":
            con_indice = False
            i += 1
        elif a.startswith("--"):
            print("unknown option: " + a, file=sys.stderr)
            return 2
        else:
            pos.append(a)
            i += 1

    if len(pos) < 3:
        print("usage: mkavi.py output.avi fps a.jpg [b.jpg ...] [--audio f]", file=sys.stderr)
        return 2
    out, fps, jpgs = pos[0], int(pos[1]), pos[2:]
    if fps <= 0:
        print("fps must be > 0", file=sys.stderr)
        return 2
    frames = [open(p, "rb").read() for p in jpgs]
    if not frames:
        print("no frames", file=sys.stderr)
        return 2
    w, h = jpeg_dims(frames[0])
    maxframe = max(len(f) for f in frames)

    pcm = bloques = None
    if audio_in:
        try:
            if audio_in.lower().endswith(".wav"):
                pcm, arate, acanales, _ = leer_wav(audio_in)
                if arate != rate or acanales != canales:
                    print("warning: WAV %d Hz %d ch (expected %d Hz %d ch); using the WAV's values"
                          % (arate, acanales, rate, canales), file=sys.stderr)
                    rate, canales = arate, acanales
            else:
                pcm, arate, acanales, _ = leer_pcm_crudo(audio_in, rate, canales)
        except ValueError as e:
            print("audio: " + str(e), file=sys.stderr)
            return 1
        bloques, total_muestras = recortar_y_encuadrar(pcm, rate, canales, len(frames), fps, offset_ms)
        bloque_bytes = canales * 2
    else:
        total_muestras = 0
        bloque_bytes = 0

    micros = int(round(1000000.0 / fps))
    maxaudio = max((len(b) for b in bloques), default=0) if bloques else 0
    maxchunk = max(maxframe, maxaudio)
    flags = AVIF_HASINDEX | AVIF_ISINTERLEAVED if con_indice else AVIF_ISINTERLEAVED
    avih = struct.pack("<IIIIIIIIII4I", micros, maxchunk * fps, 0, flags,
                       len(frames), 0, 2 if audio_in else 1, maxchunk, w, h,
                       0, 0, 0, 0)
    strh_v = struct.pack("<4s4sIHHIIIIIIII4h", b"vids", b"MJPG", 0, 0, 0, 0,
                         1, fps, 0, len(frames), maxframe, 0xFFFFFFFF, 0,
                         0, 0, w, h)
    strf_v = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, FCC_MJPG,
                         w * h * 3, 0, 0, 0, 0)
    strl_v = lst(b"strl", chunk(b"strh", strh_v) + chunk(b"strf", strf_v))

    strl_a = b""
    if audio_in:
        strh_a = struct.pack("<4s4sIHHIIIIIIII4h", b"auds", b"\x00\x00\x00\x00",
                             0, 0, 0, 0, 1, rate, 0, total_muestras,
                             max(len(b) for b in bloques), 0xFFFFFFFF,
                             bloque_bytes, 0, 0, 0, 0)
        strf_a = struct.pack("<HHIIHHH", 1, canales, rate,
                             rate * bloque_bytes, bloque_bytes, 16, 0)
        strl_a = lst(b"strl", chunk(b"strh", strh_a) + chunk(b"strf", strf_a))

    hdrl = lst(b"hdrl", chunk(b"avih", avih) + strl_v + strl_a)

    movi = b""
    idx = b""
    off = 4  # idx1 offsets relative to the 'movi' fourcc
    for i, f in enumerate(frames):
        c = chunk(b"00dc", f)
        idx += b"00dc" + struct.pack("<III", AVIIF_KEYFRAME, off, len(f))
        movi += c
        off += len(c)
        if audio_in:
            b = bloques[i]
            if b:
                c = chunk(b"01wb", b)
                idx += b"01wb" + struct.pack("<III", AVIIF_KEYFRAME, off, len(b))
                movi += c
                off += len(c)
    movi_l = lst(b"movi", movi)
    idx1 = chunk(b"idx1", idx) if con_indice else b""
    body = b"AVI " + hdrl + movi_l + idx1
    data = b"RIFF" + struct.pack("<I", len(body)) + body
    open(out, "wb").write(data)

    dur = len(frames) / float(fps)
    if audio_in:
        print("avi %s %d frames %dx%d @%dfps audio=%dHz/%dch dur=%.3fs %d B"
              % (out, len(frames), w, h, fps, rate, canales, dur, len(data)))
    else:
        print("avi %s %d frames %dx%d @%dfps dur=%.3fs %d B"
              % (out, len(frames), w, h, fps, dur, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

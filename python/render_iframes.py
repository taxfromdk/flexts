#!/usr/bin/env python3
"""Render 100 random complete I-frames from PID 0x42 to JPEG files."""

import argparse
import io
import os
import sys
import random
import subprocess
import tempfile
import time

sys.path.insert(0, os.path.dirname(__file__))
import flexts

TS_FILE = "data/video.ts"
INDEX_FILE = "data/video.ts.index"
OUTPUT_DIR = "data/iframes"
PID = 0x42
COUNT = 100


def extract_pat_pmt(ts_path):
    """Extract PAT and PMT packets from the start of the TS file."""
    pat_pmt = bytearray()
    with open(ts_path, "rb") as f:
        header = f.read(64 * 1024)
    for i in range(0, len(header) - 188 + 1, 188):
        if header[i] != 0x47:
            continue
        pid = ((header[i + 1] & 0x1F) << 8) | header[i + 2]
        if pid == 0x0000 or pid == 0x0020:
            pat_pmt.extend(header[i : i + 188])
    return bytes(pat_pmt)


def decode_iframe(ts_path, entry, pat_pmt, output_jpg):
    """Extract a TS fragment and decode it to JPEG using ffmpeg.
    Returns (success, bytes_read) tuple."""
    ts_range = entry.file_end - entry.file_offset
    with open(ts_path, "rb") as f:
        f.seek(entry.file_offset)
        ts_data = f.read(ts_range)

    with tempfile.NamedTemporaryFile(suffix=".ts", delete=False) as tmp:
        tmp.write(pat_pmt)
        tmp.write(ts_data)
        tmp_path = tmp.name

    try:
        result = subprocess.run(
            [
                "ffmpeg", "-y", "-i", tmp_path,
                "-frames:v", "1", "-update", "1",
                "-q:v", "2", output_jpg,
            ],
            capture_output=True,
        )
        ok = result.returncode == 0 and os.path.exists(output_jpg)
        return ok, len(pat_pmt) + ts_range
    finally:
        os.unlink(tmp_path)


def fmt_bytes(n):
    if n < 1024:
        return f"{n} B"
    if n < 1024 * 1024:
        return f"{n / 1024:.1f} KB"
    if n < 1024 * 1024 * 1024:
        return f"{n / (1024 * 1024):.2f} MB"
    return f"{n / (1024 * 1024 * 1024):.2f} GB"


def main():
    parser = argparse.ArgumentParser(description="Render random I-frames from a TS file")
    parser.add_argument("--display", action="store_true",
                        help="Display each frame on screen (requires feh)")
    parser.add_argument("--count", type=int, default=COUNT,
                        help=f"Number of frames to render (default: {COUNT})")
    args = parser.parse_args()

    t0 = time.monotonic()

    # Load or build index
    if os.path.exists(INDEX_FILE):
        t_load = time.monotonic()
        idx = flexts.TsIndex.load(INDEX_FILE)
        t_load = time.monotonic() - t_load
        idx_size = os.path.getsize(INDEX_FILE)
        print(f"Index loaded: {INDEX_FILE} ({fmt_bytes(idx_size)}) in {t_load:.3f}s")
    else:
        t_build = time.monotonic()
        idx = flexts.TsIndex.build(TS_FILE)
        t_build = time.monotonic() - t_build
        idx.save(INDEX_FILE)
        idx_size = os.path.getsize(INDEX_FILE)
        print(f"Index built and saved: {INDEX_FILE} ({fmt_bytes(idx_size)}) in {t_build:.3f}s")

    print(f"TS file:  {fmt_bytes(idx.file_size)}  ({idx.total_packets} packets)")
    print(f"PIDs:     {idx.pid_count}")

    # Get complete I-frame indices
    iframes = idx.complete_iframes(PID)
    total_entries = idx.entry_count(PID)
    print(f"PID 0x{PID:04X}: {total_entries} PES packets, "
          f"{len(iframes)} complete I-frames (with VPS/SPS/PPS)")

    if len(iframes) == 0:
        print("No complete I-frames found!")
        return

    # Pick random frames
    count = min(args.count, len(iframes))
    selected = random.sample(iframes, count)
    selected.sort()

    # Prepare output
    os.makedirs(OUTPUT_DIR, exist_ok=True)
    pat_pmt = extract_pat_pmt(TS_FILE)

    print(f"\nRendering {count} I-frames to {OUTPUT_DIR}/")
    print(f"{'─' * 70}")

    screen = None
    if args.display:
        import pygame
        pygame.init()
        pygame.display.set_caption("flexts I-frame viewer")
        screen = pygame.display.set_mode((1280, 720), pygame.RESIZABLE)

    success = 0
    total_ts_bytes = 0
    total_jpg_bytes = 0
    t_render_start = time.monotonic()

    for i, seq in enumerate(selected):
        entry = idx.get_entry(PID, seq)
        pts_s = entry.pts_seconds
        ts_range = entry.file_end - entry.file_offset
        output_jpg = os.path.join(OUTPUT_DIR, f"{seq:06d}_{pts_s:.3f}.jpg")

        ok, bytes_read = decode_iframe(TS_FILE, entry, pat_pmt, output_jpg)
        total_ts_bytes += bytes_read

        if ok:
            success += 1
            jpg_size = os.path.getsize(output_jpg)
            total_jpg_bytes += jpg_size
            elapsed = time.monotonic() - t_render_start
            avg_ts = total_ts_bytes / success
            avg_jpg = total_jpg_bytes / success
            avg_time = elapsed / success
            print(f"  [{i+1:3d}/{count}] PES #{seq:6d}  PTS={pts_s:9.3f}s  "
                  f"read={fmt_bytes(bytes_read):>10s}  JPG={fmt_bytes(jpg_size):>10s}  "
                  f"| avg: read={fmt_bytes(avg_ts):>10s}  JPG={fmt_bytes(avg_jpg):>10s}  "
                  f"{avg_time:.3f}s/frame  total={fmt_bytes(total_ts_bytes)}")

            if screen is not None:
                img = pygame.image.load(output_jpg)
                # Scale to fit window while preserving aspect ratio
                win_w, win_h = screen.get_size()
                img_w, img_h = img.get_size()
                scale = min(win_w / img_w, win_h / img_h)
                scaled = pygame.transform.smoothscale(
                    img, (int(img_w * scale), int(img_h * scale)))
                screen.fill((0, 0, 0))
                x = (win_w - scaled.get_width()) // 2
                y = (win_h - scaled.get_height()) // 2
                screen.blit(scaled, (x, y))
                pygame.display.set_caption(
                    f"PES #{seq} PTS={pts_s:.3f}s  [{i+1}/{count}]  "
                    f"read={fmt_bytes(bytes_read)}")
                pygame.display.flip()
                # Process events so the window stays responsive
                for ev in pygame.event.get():
                    if ev.type == pygame.QUIT:
                        pygame.quit()
                        screen = None
                    elif ev.type == pygame.VIDEORESIZE:
                        screen = pygame.display.set_mode(
                            (ev.w, ev.h), pygame.RESIZABLE)
        else:
            print(f"  [{i+1:3d}/{count}] PES #{seq:6d}  FAILED")

    if screen is not None:
        import pygame
        pygame.quit()

    t_render = time.monotonic() - t_render_start
    t_total = time.monotonic() - t0

    print(f"{'─' * 70}")
    print(f"\nStats:")
    print(f"  Frames:         {success}/{count} rendered")
    print(f"  TS data read:   {fmt_bytes(total_ts_bytes)} "
          f"(of {fmt_bytes(idx.file_size)} total, "
          f"{total_ts_bytes / idx.file_size * 100:.4f}%)")
    print(f"  Index reads:    {fmt_bytes(idx_size)} (PID table + {count} entry lookups)")
    print(f"  Total transfer: {fmt_bytes(total_ts_bytes + idx_size)}")
    print(f"  JPG output:     {fmt_bytes(total_jpg_bytes)} "
          f"(avg {fmt_bytes(total_jpg_bytes // max(success, 1))}/frame)")
    print(f"  Render time:    {t_render:.2f}s ({t_render / max(success, 1):.3f}s/frame)")
    print(f"  Total time:     {t_total:.2f}s")


if __name__ == "__main__":
    main()

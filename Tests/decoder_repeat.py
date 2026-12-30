r"""Run after a debug build: python Tests\decoder_repeat.py [--ffmpeg PATH]."""

import argparse
import ctypes
import mmap
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import uuid


class VideoHeader(ctypes.Structure):
    _fields_ = [
        ("width", ctypes.c_uint32), ("height", ctypes.c_uint32),
        ("pixelFormat", ctypes.c_uint32), ("dataSize", ctypes.c_uint32),
        ("frameIndex", ctypes.c_uint32), ("absoluteFrame", ctypes.c_int64),
        ("isReady", ctypes.c_uint32), ("writeIndex", ctypes.c_uint32),
        ("readIndex", ctypes.c_uint32), ("lastHeartbeat", ctypes.c_uint32),
        ("decoderState", ctypes.c_uint32), ("shouldExit", ctypes.c_uint32),
        ("errorMessage", ctypes.c_char * 256), ("errorCode", ctypes.c_uint32),
        ("hasAudio", ctypes.c_uint32), ("videoPTS", ctypes.c_double),
        ("videoFPS", ctypes.c_double), ("command", ctypes.c_uint32),
        ("commandAck", ctypes.c_uint32), ("videoPath", ctypes.c_char * 512),
        ("seekFrame", ctypes.c_int64), ("loopEnabled", ctypes.c_uint32),
        ("targetFPS", ctypes.c_float), ("videoDuration", ctypes.c_float),
        ("videoPosition", ctypes.c_float), ("reversePlayback", ctypes.c_uint32),
        ("stopAtBoundary", ctypes.c_uint32),
    ]


def chunk(name, data):
    return name + struct.pack("<I", len(data)) + data + (b"\0" if len(data) % 2 else b"")


def list_chunk(kind, data):
    return chunk(b"LIST", kind + data)


def make_video(path):
    width, height, fps, frames = 32, 24, 10, 20
    size = width * height * 3
    avih = struct.pack("<14I", 1000000 // fps, size * fps, 0, 0x10,
                       frames, 0, 1, size, width, height, 0, 0, 0, 0)
    strh = struct.pack("<4s4sIHHIIIIIIIIhhhh", b"vids", b"DIB ", 0, 0, 0,
                       0, 1, fps, 0, frames, size, 0xffffffff, 0, 0, 0, width, height)
    strf = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, size, 0, 0, 0, 0)
    hdrl = list_chunk(b"hdrl", chunk(b"avih", avih) +
                      list_chunk(b"strl", chunk(b"strh", strh) + chunk(b"strf", strf)))
    movi = list_chunk(b"movi", b"".join(chunk(b"00db", bytes([i * 10]) * size)
                                        for i in range(frames)))
    path.write_bytes(chunk(b"RIFF", b"AVI " + hdrl + movi))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ffmpeg", help="optionally encode MPEG-4 with B-frames before testing")
    args = parser.parse_args()
    exe = (Path(__file__).resolve().parents[1] / "build" / "windows" / "x64" /
           "debug" / "MediaFramework_Decoders" / "VideoDecoder.exe")

    with tempfile.TemporaryDirectory(prefix="mediaframework-test-") as directory:
        source = Path(directory) / "source.avi"
        make_video(source)
        if args.ffmpeg:
            compressed = Path(directory) / "source.mp4"
            subprocess.run([args.ffmpeg, "-loglevel", "error", "-y", "-i", str(source),
                            "-c:v", "mpeg4", "-g", "12", "-bf", "2", str(compressed)], check=True)
            source = compressed

        name = "MF_repeat_test_" + uuid.uuid4().hex
        mapping = mmap.mmap(-1, 1024 * 1024, tagname=name)
        header = VideoHeader.from_buffer(mapping)
        process = subprocess.Popen([str(exe), name], stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        def wait_for(predicate, label):
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if header.decoderState == 4:
                    raise AssertionError(f"decoder error: {header.errorMessage!r}")
                if predicate():
                    return
                time.sleep(0.005)
            raise AssertionError(f"{label}: state={header.decoderState}, frame={header.frameIndex}, "
                                 f"position={header.videoPosition}, reverse={header.reversePlayback}")

        def play(repeat):
            header.videoPath = os.fsencode(source)
            header.seekFrame = -1
            header.loopEnabled = repeat
            header.reversePlayback = 0
            header.stopAtBoundary = 0
            header.frameIndex = 0
            header.commandAck = 0
            header.command = 1
            wait_for(lambda: header.frameIndex > 0 and header.decoderState == 2, "first frame")
            assert abs(header.videoDuration - 2.0) < 0.02

        try:
            wait_for(lambda: header.decoderState == 1, "decoder ready")
            play(2)
            wait_for(lambda: header.reversePlayback == 1, "reverse started")
            first = header.videoPosition
            wait_for(lambda: header.reversePlayback == 1 and header.videoPosition < first - 0.3,
                     "reverse frames")
            for _ in range(10):
                frame = header.frameIndex
                position = header.videoPosition
                pixel = mapping[ctypes.sizeof(VideoHeader) + header.readIndex * header.dataSize]
                if frame == header.frameIndex and abs(pixel - round(position * 10) * 10) <= 15:
                    break
                time.sleep(0.005)
            else:
                raise AssertionError(f"reverse frame pixel {pixel} does not match position {position}")
            header.stopAtBoundary = 1
            wait_for(lambda: header.decoderState == 1, "reverse boundary")
            assert header.videoPosition <= 0.1

            play(1)
            wait_for(lambda: header.frameIndex > 20 and header.videoPosition < 0.5, "loop restart")
            header.stopAtBoundary = 1
            wait_for(lambda: header.decoderState == 1, "loop boundary")
            assert header.videoPosition >= 1.8

            play(0)
            wait_for(lambda: header.decoderState == 1, "one-shot end")
            assert header.frameIndex == 20
            print("Video repeat, reverse frames, and boundary stops passed")
        finally:
            header.shouldExit = 1
            try:
                _, error = process.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                _, error = process.communicate()
            if error:
                print(error.decode(errors="replace"))
            del header
            mapping.close()


if __name__ == "__main__":
    main()

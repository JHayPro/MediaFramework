r"""Run after a debug build: python Tests\decoder_pingpong_audio.py [--ffmpeg PATH]."""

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

from decoder_repeat import VideoHeader, chunk, list_chunk


class AudioHeader(ctypes.Structure):
    _fields_ = [
        ("isPlaying", ctypes.c_uint32), ("shouldExit", ctypes.c_uint32),
        ("lastHeartbeat", ctypes.c_uint32), ("decoderState", ctypes.c_uint32),
        ("currentAudioPTS", ctypes.c_double), ("targetVideoPTS", ctypes.c_double),
        ("syncDriftMs", ctypes.c_int32), ("positions", ctypes.c_float * 12),
        ("volume", ctypes.c_float), ("maxDistance", ctypes.c_float), ("minDistance", ctypes.c_float),
        ("sampleRate", ctypes.c_uint32), ("channels", ctypes.c_uint32),
        ("errorMessage", ctypes.c_char * 256), ("errorCode", ctypes.c_uint32),
        ("command", ctypes.c_uint32), ("commandAck", ctypes.c_uint32),
        ("audioPath", ctypes.c_char * 512), ("loopEnabled", ctypes.c_uint32),
        ("seekTime", ctypes.c_float), ("reserved", ctypes.c_uint32 * 4),
    ]


def make_video(path):
    width, height, fps, frames, rate = 32, 24, 10, 30, 22050
    size = width * height * 3
    samples = rate // fps
    avih = struct.pack("<14I", 1000000 // fps, size * fps + rate, 0, 0x10,
                       frames, 0, 2, size, width, height, 0, 0, 0, 0)
    vstrh = struct.pack("<4s4sIHHIIIIIIIIhhhh", b"vids", b"DIB ", 0, 0, 0,
                        0, 1, fps, 0, frames, size, 0xffffffff, 0, 0, 0, width, height)
    vstrf = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, size, 0, 0, 0, 0)
    astrh = struct.pack("<4s4sIHHIIIIIIIIhhhh", b"auds", b"\0\0\0\0", 0, 0, 0,
                        0, 1, rate, 0, frames * samples, samples, 0xffffffff, 1, 0, 0, 0, 0)
    astrf = struct.pack("<HHIIHHH", 1, 1, rate, rate, 1, 8, 0)
    hdrl = list_chunk(b"hdrl", chunk(b"avih", avih) +
                      list_chunk(b"strl", chunk(b"strh", vstrh) + chunk(b"strf", vstrf)) +
                      list_chunk(b"strl", chunk(b"strh", astrh) + chunk(b"strf", astrf)))
    media = []
    for frame in range(frames):
        media.extend((chunk(b"00db", bytes([frame]) * size), chunk(b"01wb", bytes([128]) * samples)))
    path.write_bytes(chunk(b"RIFF", b"AVI " + hdrl + list_chunk(b"movi", b"".join(media))))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ffmpeg", help="optionally encode MPEG-4 with B-frames before testing")
    args = parser.parse_args()
    bindir = (Path(__file__).resolve().parents[1] / "build" / "windows" / "x64" /
              "debug" / "MediaFramework_Decoders")

    with tempfile.TemporaryDirectory(prefix="mediaframework-audio-test-") as directory:
        source = Path(directory) / "source.avi"
        make_video(source)
        if args.ffmpeg:
            compressed = Path(directory) / "compressed.avi"
            subprocess.run([args.ffmpeg, "-loglevel", "error", "-y", "-i", str(source),
                            "-c:v", "mpeg4", "-g", "12", "-bf", "2", "-c:a", "pcm_s16le",
                            str(compressed)], check=True)
            source = compressed
        suffix = uuid.uuid4().hex
        video_name = "Local\\MediaFramework_Decoder_" + suffix
        audio_name = "Local\\MediaFrameworkAudio_Decoder_" + suffix
        vm = mmap.mmap(-1, 1024 * 1024, tagname=video_name)
        am = mmap.mmap(-1, 65536, tagname=audio_name)
        video, audio = VideoHeader.from_buffer(vm), AudioHeader.from_buffer(am)
        audio.volume, audio.maxDistance, audio.minDistance = 0.0, 30.0, 1.0
        vp = subprocess.Popen([str(bindir / "VideoDecoder.exe"), video_name],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        ap = subprocess.Popen([str(bindir / "AudioDecoder.exe"), audio_name],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        def wait_for(predicate, label):
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if video.decoderState == 4 or audio.decoderState == 4:
                    raise AssertionError(f"video={video.errorMessage!r}, audio={audio.errorMessage!r}")
                if predicate():
                    return
                time.sleep(0.005)
            raise AssertionError(f"{label}: video={video.decoderState}, position={video.videoPosition}, "
                                 f"reverse={video.reversePlayback}, audio={audio.decoderState}")

        try:
            wait_for(lambda: video.decoderState == 1 and audio.decoderState == 1, "ready")
            video.videoPath = audio.audioPath = os.fsencode(source)
            video.seekFrame = -1
            video.loopEnabled = audio.loopEnabled = 2
            video.command = audio.command = 1
            wait_for(lambda: video.frameIndex > 0 and audio.isPlaying, "forward audio")
            wait_for(lambda: video.reversePlayback == 1, "reverse started")
            wait_for(lambda: not audio.isPlaying, "reverse audio stopped")
            assert video.reversePlayback == 1
            wait_for(lambda: video.reversePlayback == 0 and video.frameIndex > 30, "forward restart")
            wait_for(lambda: audio.isPlaying, "forward audio restarted")
            assert video.reversePlayback == 0
            print("Ping-pong audio stops in reverse and restarts forward")
        finally:
            video.shouldExit = audio.shouldExit = 1
            for process in (vp, ap):
                try:
                    _, error = process.communicate(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    _, error = process.communicate()
                if error:
                    print(error.decode(errors="replace"))
            del video, audio
            vm.close()
            am.close()


if __name__ == "__main__":
    main()

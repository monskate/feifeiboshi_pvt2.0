# batch_convert_to_protocol_v3.py
import librosa
import opuslib
import struct
import sys
import tqdm
import numpy as np
import argparse
import pyloudnorm as pyln
import os
from glob import glob

def encode_audio_to_opus(input_file, output_file, target_lufs=None):
    audio, sample_rate = librosa.load(input_file, sr=None, mono=False, dtype=np.float32)

    if audio.ndim == 2:
        audio = librosa.to_mono(audio)

    if target_lufs is not None:
        print(f"[{os.path.basename(input_file)}] Applying loudness normalization...")
        meter = pyln.Meter(sample_rate)
        current_loudness = meter.integrated_loudness(audio)
        audio = pyln.normalize.loudness(audio, current_loudness, target_lufs)
        print(f"[{os.path.basename(input_file)}] Loudness adjusted: {current_loudness:.1f} -> {target_lufs} LUFS")

    target_sample_rate = 16000
    if sample_rate != target_sample_rate:
        audio = librosa.resample(audio, orig_sr=sample_rate, target_sr=target_sample_rate)
        sample_rate = target_sample_rate

    audio = (audio * 32767).astype(np.int16)

    encoder = opuslib.Encoder(sample_rate, 1, opuslib.APPLICATION_AUDIO)

    with open(output_file, 'wb') as f:
        duration = 60  # 60ms per frame
        frame_size = int(sample_rate * duration / 1000)
        for i in range(0, len(audio) - frame_size, frame_size):
            frame = audio[i:i + frame_size]
            opus_data = encoder.encode(frame.tobytes(), frame_size=frame_size)
            packet = struct.pack('>BBH', 0, 0, len(opus_data)) + opus_data
            f.write(packet)

def batch_convert(folder_path, target_lufs=None):
    wav_files = glob(os.path.join(folder_path, '*.wav'))
    if not wav_files:
        print("No .wav files found.")
        return
    for wav_file in tqdm.tqdm(wav_files, desc="Converting"):
        output_file = os.path.splitext(wav_file)[0] + '.p3'
        try:
            encode_audio_to_opus(wav_file, output_file, target_lufs)
        except Exception as e:
            print(f"Error processing {wav_file}: {e}", file=sys.stderr)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description='Batch convert .wav to .p3 (Protocol v3 Opus) with optional loudness normalization')
    parser.add_argument('-l', '--lufs', type=float, default=-16.0,
                        help='Target loudness in LUFS (default: -16)')
    parser.add_argument('-d', '--disable-loudnorm', action='store_true',
                        help='Disable loudness normalization')
    args = parser.parse_args()

    target_lufs = None if args.disable_loudnorm else args.lufs
    batch_convert(os.getcwd(), target_lufs)

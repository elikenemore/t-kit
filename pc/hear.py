# /// script
# requires-python = ">=3.10,<3.14"
# dependencies = ["faster-whisper>=1.2", "numpy"]
# ///
"""Speech to text on this computer. Reads paths of .wav files, one a line, and prints {"text": ...} for each.
The first start downloads the speech model (about 480 MB) from Hugging Face."""
import json, os, sys, wave
import numpy as np
from faster_whisper import WhisperModel

model = WhisperModel(os.environ.get("TKIT_SPEECH", "small.en"), device="cpu", compute_type="int8", cpu_threads=min(8, os.cpu_count() or 4))
print(json.dumps({"ready": True}), flush=True)
for path in sys.stdin:
    try:
        with wave.open(path.strip()) as w:  # the device records 16 kHz mono, which is what the model wants
            sound = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float32) / 32768
        parts, _ = model.transcribe(sound, language="en", beam_size=5, vad_filter=True, condition_on_previous_text=False,
                                    initial_prompt="Make an app for the T-Embed. Open the timer. Show the weather. Scan for Bluetooth and Wi-Fi.")
        print(json.dumps({"text": " ".join(p.text.strip() for p in parts)}), flush=True)
    except Exception as e:
        print(json.dumps({"error": str(e)}), flush=True)

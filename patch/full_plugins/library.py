"""Prepare the pinned ft8_lib tree without modifying the user's checkout."""

import io
from pathlib import Path
import subprocess
import zipfile

REVISION = "9fec6ca39886edbf96f4f5e71edc76da5074e871"
ADAPTER = Path(__file__).resolve().parents[2] / "third_party/ft8_lib-mode-plugins.patch"


def prepare_library(checkout, destination):
    archive = subprocess.check_output([
        "git", "-C", checkout, "archive", "--format=zip", REVISION,
        "LICENSE", "ft8", "common", "fft",
    ])
    with zipfile.ZipFile(io.BytesIO(archive)) as source:
        source.extractall(destination)
    subprocess.run(["git", "init", "--quiet", destination], check=True)
    subprocess.run(["git", "-C", destination, "apply", "--unidiff-zero", ADAPTER], check=True)

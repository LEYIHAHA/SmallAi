#!/usr/bin/env python
"""
Download EMNIST (ByClass) and prepare train/data/EMNIST/raw for train.py.

Usage:
    python download_data.py

Downloads gzip.zip (~536 MB) from NIST, keeps it as train/data/gzip.zip,
then extracts the 4 ByClass idx files (train/test images + labels) into
train/data/EMNIST/raw/ in the binary idx format train.py expects.
"""
import gzip
import os
import sys
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data")
RAW = os.path.join(DATA, "EMNIST", "raw")
ZIP = os.path.join(DATA, "gzip.zip")
URL = "https://biometrics.nist.gov/cs_links/EMNIST/gzip.zip"
ZIP_SIZE = 561753746


def download():
    os.makedirs(DATA, exist_ok=True)
    if os.path.exists(ZIP) and os.path.getsize(ZIP) == ZIP_SIZE:
        print("gzip.zip already present.")
        return
    tmp = ZIP + ".part"
    print("downloading", URL)
    with urllib.request.urlopen(URL) as r, open(tmp, "wb") as f:
        total = int(r.headers.get("Content-Length") or ZIP_SIZE)
        done = 0
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
            done += len(chunk)
            sys.stdout.write(f"\r  {done / 1e6:7.1f} / {total / 1e6:.1f} MB")
            sys.stdout.flush()
    print()
    os.replace(tmp, ZIP)


def extract():
    os.makedirs(RAW, exist_ok=True)
    with zipfile.ZipFile(ZIP) as z:
        for split in ("train", "test"):
            for kind, n in (("images", 3), ("labels", 1)):
                name = f"emnist-byclass-{split}-{kind}-idx{n}-ubyte"
                dst = os.path.join(RAW, name)
                if os.path.exists(dst) and os.path.getsize(dst) > 0:
                    continue
                member = f"gzip/{name}.gz"
                with z.open(member) as f, open(dst, "wb") as o:
                    o.write(gzip.decompress(f.read()))
                print("extracted", name)


def main():
    download()
    extract()
    print("dataset ready:", RAW)


if __name__ == "__main__":
    main()

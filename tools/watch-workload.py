"""Produce the dev10 directory workload on the designated test tree. Only the extract fixture is changed."""
import io
import json
from pathlib import Path
import sys
import tarfile
import time


def extract(directory, out):
    archive = out / "fixture.tar"
    with tarfile.open(str(archive), "w") as tar:
        for i in range(10000):
            info = tarfile.TarInfo("batch-%05d" % i)
            info.size = 1
            tar.addfile(info, io.BytesIO(b"x"))
    if any(directory.iterdir()):
        raise RuntimeError("extraction fixture must be empty")
    with tarfile.open(str(archive), "r") as tar:
        # The archive was generated here and contains only fixed, plain local names.
        tar.extractall(str(directory))


def churn(directory, out, seconds):
    start = time.monotonic()
    batches = 0
    while time.monotonic() < start + seconds:
        for i in range(32):
            path = directory / ("temp-%05d-%02d" % (batches, i))
            path.write_bytes(b"new")
            moved = path.with_suffix(".moved")
            path.rename(moved)
            moved.unlink()
        batches += 1
        time.sleep(max(0, min(batches, seconds) + start - time.monotonic()))
    # A deleted batch member offsets the final marker, retaining the previous total.
    (directory / "batch-00000").unlink()
    (directory / "batch-00001").rename(directory / "batch-renamed")
    (directory / "slothfind-final-marker").write_bytes(b"finished")
    stopped = time.monotonic()
    (out / "stop-time").write_text(str(stopped))
    print(json.dumps(dict(seconds=stopped-start, batches=batches, creates=batches*32,
                          renames=batches*32, deletes=batches*32)), flush=True)


if __name__ == "__main__":
    mode, root, out = sys.argv[1:4]
    fixture = Path(root) / "dev10-extracted"
    if mode == "extract":
        extract(fixture, Path(out))
    elif mode == "churn":
        churn(fixture, Path(out), int(sys.argv[4]))
    else:
        raise SystemExit("expected extract or churn")

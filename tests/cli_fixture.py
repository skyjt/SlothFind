"""Compare raw CLI output to an independent GNU find traversal in a disposable tree."""
import os
import subprocess
import sys
import tempfile

cli = sys.argv[1]
with tempfile.TemporaryDirectory() as directory:
    root = os.fsencode(directory)
    for sub in [b"A", b"B", b".hidden", b"skip"]:
        os.mkdir(os.path.join(root, sub))
    names = [b"A/\xff" + "报告".encode(), "A/报告.pdf".encode(), "B/报告.pdf".encode(),
             b"A/space # %\n.txt", b".hidden/hidden", b"skip/excluded", b"B/Office.docx"]
    for name in names:
        with open(os.path.join(root, name), "wb") as stream:
            stream.write(name)
    os.symlink(b"A", os.path.join(root, b"link"))
    args = [cli, "--root", root, "--exclude", os.path.join(root, b"skip"), "--null"]
    def output(extra):
        data = subprocess.check_output(args + extra)
        return data.rstrip(b"\0").split(b"\0") if data else []
    reference = subprocess.check_output(["find", root, "-mindepth", "1", "(", "-name", ".*", "-o", "-path",
                                         os.path.join(root, b"skip"), ")", "-prune", "-o", "-print0"])
    actual = output([])
    assert sorted(actual) == sorted(reference.rstrip(b"\0").split(b"\0"))
    assert len(set(actual)) == len(actual)
    assert output(["ext:pdf"]) == [os.path.join(root, x) for x in names[1:3]]
    assert len(output(["报告"])) == 3
    assert output(["--type", "folder", "file:"]) == []
    assert subprocess.run(args + ["size:>bad"], stderr=subprocess.PIPE).returncode == 2

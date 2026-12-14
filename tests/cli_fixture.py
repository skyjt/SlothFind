"""Compare raw CLI output to an independent GNU find traversal in a disposable tree."""
import os
import subprocess
import sys
import tempfile

cli = sys.argv[1]
with tempfile.TemporaryDirectory() as directory:
    os.environ["XDG_CONFIG_HOME"] = os.path.join(directory, ".config")
    root = os.fsencode(directory)
    for sub in [b"A", b"B", b".hidden", b"skip"]:
        os.mkdir(os.path.join(root, sub))
    names = [b"A/\xff" + "报告".encode(), "A/报告.pdf".encode(), "B/报告.pdf".encode(),
             b"A/space # %\n.txt", b".hidden/hidden", b"skip/excluded", b"B/Office.docx", b".dotfile"]
    for name in names:
        with open(os.path.join(root, name), "wb") as stream:
            stream.write(name)
    os.symlink(b"A", os.path.join(root, b"link"))
    args = [cli, "--root", root, "--exclude", os.path.join(root, b"skip"), "--null"]
    def output(extra):
        data = subprocess.check_output(args + extra)
        return data.rstrip(b"\0").split(b"\0") if data else []
    reference = subprocess.check_output(["find", root, "-mindepth", "1", "(", "-name", ".*", "!", "-type", "d",
                                         "-o", "-path", os.path.join(root, b"skip"), ")", "-prune", "-o", "-print0"])
    actual = output([])
    assert sorted(actual) == sorted(reference.rstrip(b"\0").split(b"\0"))
    assert len(set(actual)) == len(actual)
    assert output(["ext:pdf"]) == [os.path.join(root, x) for x in names[1:3]]
    assert len(output(["报告"])) == 3
    assert output(["--type", "folder", "file:"]) == []
    assert subprocess.run(args + ["size:>bad"], stderr=subprocess.PIPE).returncode == 2
    if os.geteuid():
        blocked = os.path.join(root, b"B")
        expected = [path for path in actual if path != blocked and not path.startswith(blocked + b"/")]
        try:
            for mode in (0, 0o100, 0o400):
                os.chmod(blocked, mode)
                result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
                assert not result.stderr and result.stdout.rstrip(b"\0").split(b"\0") == expected
                explicit = subprocess.run([cli, "--root", blocked], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                assert explicit.returncode == 1 and not explicit.stdout and blocked in explicit.stderr
        finally:
            os.chmod(blocked, 0o700)

    # The CLI combines explicit exclusions with the GUI's saved scope, even for a single item.
    config = os.path.join(os.environ["XDG_CONFIG_HOME"], "slothfind")
    os.makedirs(config)
    assert output(["slothfind"]) == []
    with open(os.path.join(config, "slothfind.ini"), "w") as stream:
        stream.write("[General]\nexcludedPaths=@ByteArray(" + directory + "/B)\n")
        stream.write("skipHiddenRoots=@ByteArray(" + directory + ")\n")
    assert output(["ext:pdf"]) == [os.path.join(root, names[1])]
    assert output(["excluded"]) == []
    assert output(["hidden"]) == []
    os.mkdir(os.path.join(root, b"A/node_modules"))
    dependency = os.path.join(root, b"A/node_modules/marker")
    with open(dependency, "wb") as stream:
        stream.write(b"test")
    assert output(["marker"]) == []
    with open(os.path.join(config, "slothfind.ini"), "a") as stream:
        stream.write("disabledDefaultExclusions=@ByteArray(node_modules)\n")
    assert output(["marker"]) == [dependency]

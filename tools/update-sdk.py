#!/usr/bin/env python3
"""Brings another version of the foobar2000 SDK into worker/sdk, and keeps what we changed in it.

  tools/update-sdk.py ARCHIVE SHA256   replaces the SDK by that of an archive from https://www.foobar2000.org/SDK,
                                       and applies our changes to it. Nothing is downloaded, and nothing of it runs
  tools/update-sdk.py --record ARCHIVE after something in worker/sdk was changed: writes luvar.patch anew. The archive is the
                                       one that the SDK came from
  tools/update-sdk.py --check          whether worker/sdk is the original with luvar.patch, and nothing else. Needs no archive

See docs/sdk.md. Needs git, and bsdtar or 7-Zip for an archive.
"""
import hashlib, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SDK = ROOT / "worker/sdk"
PATCH, ORIGINALS, NOTICES = SDK / "luvar.patch", SDK / "originals.sha256", ROOT / "THIRD-PARTY-NOTICES.md"
PARTS = ["foobar2000/SDK", "foobar2000/shared", "foobar2000/foobar2000_component_client", "foobar2000/helpers", "pfc"]
LEFT_OUT = re.compile(r"\.xcodeproj$|\.lib$|\.rc$")
# For Visual Studio, and changed by hand so much that no patch would fit another version
ADAPTED = {"foobar2000/SDK/foobar2000_SDK.vcxproj", "foobar2000/shared/shared.vcxproj", "pfc/pfc.vcxproj",
           "foobar2000/foobar2000_component_client/foobar2000_component_client.vcxproj"}


def fail(text):
    sys.exit(text)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(*args, cwd, **more):
    env = {**os.environ, "GIT_CEILING_DIRECTORIES": str(Path(cwd).resolve().parent), "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1"}
    return subprocess.run(["git", *args], cwd=cwd, env=env, capture_output=True, text=True, **more)


def unpack(archive, wanted, to):
    """The parts that we use, with the line breaks of Unix."""
    found = digest(Path(archive).read_bytes())
    if found != wanted.lower():
        fail(f"{archive} has the SHA-256\n  {found}\nand not\n  {wanted}")
    raw = Path(to) / "raw"
    raw.mkdir()
    for tool, command in (("bsdtar", ["-xf", archive, "-C", str(raw)]), ("7zz", ["x", f"-o{raw}", archive]), ("7z", ["x", f"-o{raw}", archive])):
        if shutil.which(tool):
            subprocess.run([tool, *command], check=True, stdout=subprocess.DEVNULL)
            break
    else:
        fail("This needs bsdtar (libarchive) or 7-Zip")
    links = [p for p in raw.rglob("*") if p.is_symlink()]
    if links:
        fail(f"There are links in it, which is not expected: {links[0]}")
    files = [raw / "sdk-license.txt"]
    for part in PARTS:
        if not (raw / part).is_dir():
            fail(f"{part} is missing in it: the SDK is arranged in another way now")
        files += [p for p in (raw / part).rglob("*") if p.is_file() and not any(LEFT_OUT.search(x) for x in p.relative_to(raw).parts)]
    out = {}
    for path in files:
        data = path.read_bytes()
        out[path.relative_to(raw).as_posix()] = data if b"\0" in data else data.replace(b"\r\n", b"\n")
    return out


def write(files, to):
    for name, data in files.items():
        path = Path(to) / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def recorded():
    head, *lines = ORIGINALS.read_text().splitlines()
    _, archive, sha = head.split(maxsplit=2)
    return archive, sha, {name: value for value, name in (line.split("  ", 1) for line in lines)}


def record(archive, sha, files):
    ORIGINALS.write_text(f"# {archive} {sha}\n" + "".join(f"{digest(files[name])}  {name}\n" for name in sorted(files)))


def sources():
    return {p.relative_to(SDK).as_posix() for p in SDK.rglob("*") if p.suffix in (".c", ".cpp", ".h", ".hpp", ".inl", ".mm", ".m", ".asm")}


def check():
    """What is wrong, as lines."""
    _, _, originals = recorded()
    ours = [n for n in originals if n not in ADAPTED]
    problems = [f"{n} is missing" for n in originals if not (SDK / n).is_file()]
    problems += [f"{n} is not from the SDK" for n in sorted(sources() - originals.keys())]
    if problems:
        return problems
    with tempfile.TemporaryDirectory() as temp:
        write({n: (SDK / n).read_bytes().replace(b"\r\n", b"\n") if b"\0" not in (SDK / n).read_bytes() else (SDK / n).read_bytes() for n in ours}, temp)
        undone = git("apply", "-R", "--whitespace=nowarn", str(PATCH), cwd=temp)
        if undone.returncode:
            return ["luvar.patch is not what was changed here:", undone.stderr.strip()]
        problems = [f"{n} has a change that is not in luvar.patch" for n in ours if digest((Path(temp) / n).read_bytes()) != originals[n]]
    for part in re.split(r"^diff --git ", PATCH.read_text(), flags=re.M)[1:]:
        if not re.search(r"^\+.*luvar:", part, flags=re.M):
            problems.append(f"{part.split()[0][2:]}: no comment with \"luvar:\" says why it was changed")
    return problems


def write_patch(files):
    with tempfile.TemporaryDirectory() as temp:
        for side in ("a", "b"):
            write({n: data if side == "a" else (SDK / n).read_bytes() for n, data in files.items() if n not in ADAPTED}, Path(temp) / side)
        made = git("diff", "--no-index", "--no-prefix", "--no-ext-diff", "--no-color", "--full-index", "--no-renames", "a", "b", cwd=temp)
        if made.returncode > 1:
            fail(made.stderr)
        PATCH.write_text(made.stdout)


def update(archive, sha):
    if git("status", "--porcelain", "--", "worker/sdk", NOTICES.name, cwd=ROOT).stdout:
        fail("worker/sdk or THIRD-PARTY-NOTICES.md has changes that are not committed")
    wrong = check()
    if wrong:
        fail("\n".join(["worker/sdk is not as it was recorded. Put that right first, see --record:", *wrong]))
    before_name, before_sha, before = recorded()
    with tempfile.TemporaryDirectory() as temp:
        files = unpack(archive, sha, temp)
    now = {n: digest(data) for n, data in files.items()}
    for name in before:
        if name not in ADAPTED:
            (SDK / name).unlink()
    write({n: data for n, data in files.items() if n not in ADAPTED}, SDK)
    name = Path(archive).name
    record(name, sha.lower(), files)
    text = NOTICES.read_text().replace(before_name, name).replace(before_sha, sha.lower())
    dates = [re.search(r"\d{4}-\d\d-\d\d", n) for n in (before_name, name)]
    if all(dates):
        text = text.replace(f"that of {dates[0][0]}", f"that of {dates[1][0]}")
    NOTICES.write_text(text)

    print(f"{before_name} -> {name}: {sum(now[n] != before[n] for n in now.keys() & before.keys())} files differ, {len(now.keys() - before.keys())} are new, {len(before.keys() - now.keys())} are gone")
    applied = git("apply", "--reject", "--whitespace=nowarn", "--directory=worker/sdk", str(PATCH), cwd=ROOT)
    todo = []
    rejected = sorted(SDK.rglob("*.rej"))
    if applied.returncode:
        problems = [line for line in applied.stderr.splitlines() if line.startswith("error:")]
        todo.append("These of our changes do not fit any more. Make them by hand, or leave them out if the SDK has them now, and delete the .rej files:\n" +
                    "\n".join([f"    {p.relative_to(ROOT)}" for p in rejected] + [f"    {line}" for line in problems]))
    code = lambda names: sorted(n for n in names if n.endswith((".cpp", ".c")) and not n.startswith("foobar2000/helpers/"))
    for names, what in ((code(now.keys() - before.keys()), "New source files. CMake finds them, the project for Visual Studio beside them has to list them"),
                        (code(before.keys() - now.keys()), "Source files that are gone. Take them out of the project for Visual Studio")):
        if names:
            todo.append(what + ":\n" + "\n".join(f"    {n}" for n in names))
    changed = sorted(n for n in ADAPTED if now.get(n) != before.get(n))
    if changed:
        todo.append("Their projects for Visual Studio changed, and ours were left as they are. Compare them:\n" + "\n".join(f"    {n}" for n in changed))
    for n in ("sdk-license.txt", "pfc/pfc-license.txt"):
        if now.get(n) != before.get(n):
            todo.append(f"The license is another one now, read it first: worker/sdk/{n}")
    todo.append(f"tools/update-sdk.py --record {archive}\n    writes luvar.patch anew, with the places where things are now. Then see docs/sdk.md for what to test")
    print("\nTo do:\n" + "\n".join(f"- {t}" for t in todo))
    return 1 if applied.returncode else 0


def main(args):
    if args == ["--check"]:
        problems = check()
        print("\n".join(problems) if problems else "worker/sdk is the original with luvar.patch")
        return 1 if problems else 0
    if len(args) == 2 and args[0] == "--record":
        left = sorted(SDK.rglob("*.rej"))
        if left:
            fail(f"{left[0].relative_to(ROOT)} is still there")
        if ORIGINALS.exists():
            _, sha, _ = recorded()
        else:
            sha = re.search(r"`([0-9a-f]{64})`", NOTICES.read_text())[1]
        with tempfile.TemporaryDirectory() as temp:
            files = unpack(args[1], sha, temp)
        record(Path(args[1]).name, sha, files)
        write_patch(files)
        return main(["--check"])
    if len(args) == 2 and re.fullmatch(r"[0-9a-fA-F]{64}", args[1]):
        return update(*args)
    fail(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

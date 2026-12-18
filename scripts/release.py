"""Prepare and publish Stipple from the repository root via mise."""

import argparse
import fcntl
import re
import subprocess
import sys
from pathlib import Path
from zipfile import ZipFile

CMAKE = Path("CMakeLists.txt")
BUILD = Path("build/primary")
PACKAGES = Path("build/release")
DRAFT = "<!-- DRAFT -->"
VERSION = r"(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)"
PROJECT = re.compile(rf"^project\(Stipple VERSION ({VERSION}) ", re.MULTILINE)


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def number(version):
    if not re.fullmatch(VERSION, version):
        sys.exit(f"Expected X.Y.Z, got {version!r}")
    return tuple(map(int, version.split(".")))


def previous_release(tag):
    tags = output("gh", "api", "--paginate", "repos/{owner}/{repo}/releases",
                  "--jq", ".[] | [.tag_name, .draft] | @tsv")
    published = []
    for line in tags.splitlines():
        name, draft = line.split("\t")
        if name == tag:
            sys.exit(f"{tag} already exists on GitHub. Check published and draft releases.")
        if draft == "false" and re.fullmatch("v" + VERSION, name):
            published.append(name)
    if not published:
        sys.exit("No published vX.Y.Z release found for Stipple.")
    previous = max(published, key=lambda name: number(name[1:]))
    if number(tag[1:]) <= number(previous[1:]):
        sys.exit(f"{tag} must be newer than {previous}.")
    return previous


def prepare_notes(notes, tag, previous):
    if notes.is_file():
        print(f"Keeping existing {notes}")
        return
    # GitHub releases can have tags that are absent from the local clone.
    run("git", "fetch", "--no-tags", "origin", f"refs/tags/{previous}")
    base = output("git", "rev-parse", "FETCH_HEAD^{commit}")
    run("git", "merge-base", "--is-ancestor", base, "HEAD")
    changes = output("git", "log", "--format=- %s", f"{base}..HEAD")
    notes.parent.mkdir(exist_ok=True)
    with notes.open("x", encoding="utf-8") as file:
        file.write(f"# Stipple {tag}\n\n{DRAFT}\n{changes}\n")


def build_plugins():
    run("cmake", "-S", ".", "-B", BUILD, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_OSX_ARCHITECTURES=arm64", "-DSTIPPLE_BUILD_VST3=ON", "-DBUILD_TESTING=ON")
    run("cmake", "--build", BUILD)


def build_package(tag):
    build_plugins()
    run("ctest", "--test-dir", BUILD, "--no-tests=error", "--output-on-failure")

    artifacts = BUILD / "Stipple_artefacts/Release"
    bundles = [artifacts / "CLAP/Stipple.clap", artifacts / "VST3/Stipple.vst3"]
    PACKAGES.mkdir(parents=True, exist_ok=True)
    archive = PACKAGES / f"Stipple-{tag}-macOS-arm64.zip"
    temporary = archive.with_suffix(".tmp.zip")
    temporary.unlink(missing_ok=True)
    for bundle in bundles:
        run("codesign", "--verify", "--strict", bundle)
        run("lipo", bundle / "Contents/MacOS/Stipple", "-verify_arch", "arm64")
        run("zip", "-qry", temporary.resolve(), bundle.name, cwd=bundle.parent)
    with ZipFile(temporary) as package:
        roots = {p.split("/")[0] for p in package.namelist()}
        if package.testzip() or roots != {bundle.name for bundle in bundles}:
            sys.exit("Invalid ZIP contents.")
    temporary.replace(archive)
    print(f"Verified {archive} (Stipple.clap, Stipple.vst3)")
    return archive


def check_clean():
    changes = output("git", "status", "--porcelain")
    if changes:
        sys.exit(f"Uncommitted changes. Commit the reviewed changes before publishing.\n{changes}")


def check_github_commit(commit):
    try:
        run("gh", "api", "repos/{owner}/{repo}/git/commits/" + commit, "--silent")
    except subprocess.CalledProcessError:
        sys.exit(f"Cannot verify HEAD {commit} on GitHub. Check that it has been pushed "
                 "and that gh has repository access.")


def publish_tag(tag, commit):
    api = "repos/{owner}/{repo}/git"
    ref = f"refs/tags/{tag}"
    local = output("git", "tag", "--list", tag, "--format=%(objectname)")
    if local and output("git", "rev-parse", f"{local}^{{commit}}") != commit:
        sys.exit(f"Local {tag} points to another commit.")
    remote = output("gh", "api", f"{api}/matching-refs/tags/{tag}",
                    "--jq", f'.[] | select(.ref == "{ref}") | .object.sha')
    if remote and remote != (local or commit):
        sys.exit(f"GitHub tag {tag} points to a different object ({remote}).")
    if not local:
        run("git", "tag", tag, commit)
        local = output("git", "rev-parse", ref)
    if remote == local:
        return
    if local != commit:
        sys.exit(f"Annotated tag {tag} must already exist on GitHub before publishing.")
    run("gh", "api", "--method", "POST", f"{api}/refs",
        "-f", f"ref={ref}", "-f", f"sha={commit}", "--silent")


def publish(notes, tag, commit):
    heading, _, body = notes.read_text(encoding="utf-8").partition("\n")
    title = heading.removeprefix("# ").strip()
    if not heading.startswith("# ") or not title or not body.strip() or DRAFT in heading + body:
        sys.exit(f"Finish the title and Description in {notes} before publishing.")
    run("git", "ls-files", "--error-unmatch", notes)
    check_github_commit(commit)
    archive = build_package(tag)
    check_clean()
    if output("git", "rev-parse", "HEAD") != commit:
        sys.exit("HEAD changed during the build.")
    publish_tag(tag, commit)
    run("gh", "release", "create", tag, archive, "--verify-tag", "--title", title,
        "--notes-file", "-", input=body.strip() + "\n", text=True)


def main():
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("build")
    commands.add_parser("prepare").add_argument("version")
    commands.add_parser("publish")
    args = parser.parse_args()

    if args.command == "build":
        build_plugins()
        return

    if args.command == "publish":
        check_clean()
        commit = output("git", "rev-parse", "HEAD")
    source = CMAKE.read_text(encoding="utf-8")
    project = PROJECT.search(source)
    if not project:
        sys.exit("Cannot read Stipple VERSION from CMakeLists.txt.")
    current = project.group(1)
    version = args.version if args.command == "prepare" else current
    if number(version) < number(current):
        sys.exit(f"Cannot downgrade from {current} to {version}.")
    tag = f"v{version}"
    notes = Path(f"release-notes/{tag}.md")
    previous = previous_release(tag)
    if args.command == "prepare":
        prepare_notes(notes, tag, previous)
        if current != version:
            CMAKE.write_text(source[:project.start(1)] + version + source[project.end(1):], encoding="utf-8")
        build_package(tag)
        print(f"Review {notes} and the build results before publishing.")
    else:
        publish(notes, tag, commit)


if __name__ == "__main__":
    try:
        BUILD.mkdir(parents=True, exist_ok=True)
        with (BUILD / "release.lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            main()
    except BlockingIOError:
        sys.exit("Another Stipple build or release task is running.")
    except (OSError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))

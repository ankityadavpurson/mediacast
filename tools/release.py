"""Works out the next version and writes it down. Used by .github/workflows/release.yml. Standard library only.

    python tools/release.py next                      prints value=, latest=; value is empty when nothing needs a release
    python tools/release.py prepare <version> <latest or ""> <owner/repo> <notes file>
    python tools/release.py current                   prints the version in CMakeLists.txt

It stops rather than guesses: a bad, repeated or lower version is an error.
"""
import datetime, os, re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROJECT = re.compile(r"^(project\(MediaCast VERSION )([^ )]+)", re.M)
QUIET = r"(docs|chore|ci|test|build)(\([^)]*\))?:"      # on their own, these make no release

class Refuse(Exception): pass

def parse(v):
    if not re.fullmatch(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)", v): raise Refuse(f"Version must look like 2.1.0 (got '{v}')")
    return tuple(map(int, v.split(".")))

def latest_of(tags):
    found = [t[1:] for t in tags if re.fullmatch(r"v\d+\.\d+\.\d+", t)]     # not v2.0.0-rc1
    return max(found, key=parse, default="")

def bump_for(messages):
    """major, minor, patch, or "" when no commit needs a release. Each message is a whole commit message."""
    subjects = [m.strip().split("\n")[0] for m in messages]
    if any(re.search(r"^BREAKING[ -]CHANGE:", m, re.M) for m in messages) or any(re.match(r"[a-z]+(\([^)]*\))?!:", s) for s in subjects): return "major"
    if any(re.match(r"feat(\([^)]*\))?:", s) for s in subjects): return "minor"
    return "patch" if any(not re.match(QUIET, s) for s in subjects) else ""

def next_version(tags, messages, explicit="", bump="auto", manual=False):
    latest = latest_of(tags)
    if explicit:
        parse(explicit)
        if "v" + explicit in tags: raise Refuse(f"Tag v{explicit} already exists")
        if latest and parse(explicit) <= parse(latest): raise Refuse(f"{explicit} is not higher than the latest release, {latest}")
        return explicit
    if not latest:
        if manual: raise Refuse("There is no release yet, so give the first version, such as 1.0.0")
        return ""
    if not messages:
        if manual: raise Refuse(f"No commits since v{latest}")
        return ""
    if bump == "auto": bump = bump_for(messages)
    if not bump:
        if manual: raise Refuse(f"Only docs, chore, ci, test and build commits since v{latest}. Choose a bump to release anyway")
        return ""
    a, b, c = parse(latest)
    return {"major": f"{a + 1}.0.0", "minor": f"{a}.{b + 1}.0", "patch": f"{a}.{b}.{c + 1}"}[bump]

def notes_from(messages):
    groups = {"Added": [], "Fixed": [], "Changed": []}
    for m in messages:
        s = m.strip().split("\n")[0]
        if re.match(r"chore\(release\)", s): continue
        kind = re.match(r"(feat|fix)(\([^)]*\))?!?:", s)
        groups[{"feat": "Added", "fix": "Fixed"}[kind[1]] if kind else "Changed"].append(re.sub(r"^[a-z]+(\([^)]*\))?!?: *", "", s))
    return "\n\n".join(f"### {g}\n" + "\n".join("- " + s for s in v) for g, v in groups.items() if v) or "- Maintenance release"

def rotate(text, version, latest, repo, date, messages):
    """Moves the Unreleased notes under the new version. Gives the new changelog and this version's notes."""
    m = re.search(r"^## \[Unreleased\]\n(.*?)(?=^## \[|^\[Unreleased\]:)", text, re.M | re.S)
    if not m or not re.search(r"^\[Unreleased\]:.*$", text, re.M): raise Refuse("CHANGELOG.md has no [Unreleased] heading or link")
    notes, url = m[1].strip() or notes_from(messages), f"https://github.com/{repo}"
    text = text[:m.start()] + f"## [Unreleased]\n\n## [{version}] - {date}\n\n{notes}\n\n" + text[m.end():]
    link = f"{url}/compare/v{latest}...v{version}" if latest else f"{url}/releases/tag/v{version}"
    links = f"[Unreleased]: {url}/compare/v{version}...HEAD\n[{version}]: {link}"
    return re.sub(r"^\[Unreleased\]:.*$", lambda _: links, text, count=1, flags=re.M), notes

def set_version(text, version):
    text, n = PROJECT.subn(lambda m: m[1] + version, text)
    if n != 1: raise Refuse(f"Expected one project(MediaCast VERSION ...) line in CMakeLists.txt, found {n}")
    return text

def edit(path, change):      # keeps the file's own line endings
    raw = path.read_bytes().decode("utf-8")
    new = change(raw.replace("\r\n", "\n"))
    path.write_bytes((new.replace("\n", "\r\n") if "\r\n" in raw else new).encode("utf-8"))

def git(*a): return subprocess.run(["git", *a], cwd=ROOT, check=True, capture_output=True, encoding="utf-8").stdout
def messages_since(latest):
    return [m for m in git("log", "--no-merges", "--format=%B%x00", f"v{latest}..HEAD" if latest else "HEAD").split("\0") if m.strip()]
def current(): return PROJECT.search((ROOT / "CMakeLists.txt").read_text("utf-8"))[2]

def main(a):
    if a == ["current"]: print(current())
    elif a == ["next"]:
        tags = git("tag", "-l", "v*").split()
        latest = latest_of(tags)
        manual = os.environ.get("GITHUB_EVENT_NAME") == "workflow_dispatch"
        v = next_version(tags, messages_since(latest), os.environ.get("EXPLICIT", ""), os.environ.get("BUMP") or "auto", manual)
        print(f"value={v}\nlatest={latest}")
    elif len(a) == 5 and a[0] == "prepare":
        _, version, latest, repo, out = a
        parse(version)
        edit(ROOT / "CMakeLists.txt", lambda t: set_version(t, version))
        date, notes = datetime.datetime.now(datetime.timezone.utc).date().isoformat(), []
        def change(t):
            t, n = rotate(t, version, latest, repo, date, messages_since(latest)); notes.append(n); return t
        edit(ROOT / "CHANGELOG.md", change)
        Path(out).write_text(notes[0] + "\n", "utf-8")
        if current() != version: raise Refuse(f"CMakeLists.txt says {current()}, not {version}")
    else: raise SystemExit(__doc__)

if __name__ == "__main__":
    try: main(sys.argv[1:])
    except Refuse as e:
        print(f"::error::{e}", file=sys.stderr); sys.exit(1)

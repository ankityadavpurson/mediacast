"""Checks tools/release.py without touching git or any file: python tests/release_test.py"""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
from release import Refuse, bump_for, latest_of, next_version, rotate, set_version
bad = 0
def check(what, ok):
    global bad
    if not ok: bad += 1; print("FAIL", what)
def refuses(what, f, *a, **k):
    try: check(f"{what}: gave {f(*a, **k)!r}", False)
    except Refuse: pass

tags = ["v1.8.0", "v1.9.0", "v1.10.0", "v2.0.0-rc1", "vnext"]
check("1.10 is newer than 1.9, and an rc is not a release", latest_of(tags) == "1.10.0" and latest_of([]) == "")
check("fix is a patch", bump_for(["fix: a", "docs: b"]) == "patch")
check("no prefix is a patch", bump_for(["Tidy the window"]) == "patch")
check("feat(x) is minor", bump_for(["fix: a", "feat(tray): b"]) == "minor")
check("! is major", bump_for(["feat: a", "fix(x)!: b"]) == "major")
check("footer is major", bump_for(["fix: a\n\nmore\n\nBREAKING CHANGE: gone"]) == "major")
check("docs and ci alone are nothing", bump_for(["docs: a", "ci(x): b", "chore(release): v1.0.0"]) == "")

check("minor", next_version(tags, ["feat: a"]) == "1.11.0")
check("major", next_version(tags, ["feat!: a"]) == "2.0.0")
check("chosen bump", next_version(tags, ["docs: a"], bump="patch", manual=True) == "1.10.1")
check("explicit", next_version(tags, [], "3.0.0") == "3.0.0" and next_version([], [], "1.0.0", manual=True) == "1.0.0")
check("a push with nothing to release is skipped", next_version(tags, []) == next_version(tags, ["docs: a"]) == next_version([], ["feat: a"]) == "")
refuses("lower version", next_version, tags, ["fix: a"], "1.2.0")
refuses("same version", next_version, tags, ["fix: a"], "1.10.0")
for v in ("1.2", "v1.11.0", "1.11.0\n", "1.11.0-rc1", "01.11.0"): refuses(f"malformed {v!r}", next_version, tags, ["fix: a"], v)
refuses("first release by hand without a version", next_version, [], ["fix: a"], manual=True)
refuses("nothing new by hand", next_version, tags, [], manual=True)

log = "# Changelog\n\n## [Unreleased]\n\n### Added\n- By hand\n\n[Unreleased]: https://github.com/o/r/commits/main\n"
one, notes = rotate(log, "1.0.0", "", "o/r", "2026-01-02", ["feat: ignored"])
check("notes by hand are kept", notes == "### Added\n- By hand")
check("first release", one == "# Changelog\n\n## [Unreleased]\n\n## [1.0.0] - 2026-01-02\n\n### Added\n- By hand\n\n"
      "[Unreleased]: https://github.com/o/r/compare/v1.0.0...HEAD\n[1.0.0]: https://github.com/o/r/releases/tag/v1.0.0\n")
two, notes = rotate(one, "1.1.0", "1.0.0", "o/r", "2026-01-03", ["feat(x): new \\1", "fix: mend", "Tidy", "chore(release): v1.0.0"])
check("notes from commits", notes == "### Added\n- new \\1\n\n### Fixed\n- mend\n\n### Changed\n- Tidy")
check("second release", two.count("## [Unreleased]\n\n## [1.1.0] - 2026-01-03") == 1 and two.count("- By hand") == 1 and
      "[1.1.0]: https://github.com/o/r/compare/v1.0.0...v1.1.0\n[1.0.0]:" in two)
refuses("changelog without Unreleased", rotate, "# Changelog\n", "1.0.0", "", "o/r", "", [])

check("version written", set_version("project(MediaCast VERSION 1.0.0 LANGUAGES CXX RC)\n", "2.3.4") == "project(MediaCast VERSION 2.3.4 LANGUAGES CXX RC)\n")
refuses("version line gone", set_version, "project(MediaCast CXX RC)\n", "2.3.4")
print("release checks failed" if bad else "release checks passed"); sys.exit(bad > 0)

"""The launcher (launcher/src/carplay.c) drives DiPlay's helper the way diplay-app does: the same options,
the same stdin commands, and it reads the same log lines. This fails when one side changes and the other
did not follow, which nothing else would notice until CarPlay misbehaves in the car."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
launcher = (ROOT / "launcher/src/carplay.c").read_text()
car = (ROOT / "launcher/src/car-launcher.c").read_text()
helper = (ROOT / "packaging/diplay-helper").read_text()
app = (ROOT / "packaging/diplay-app").read_text()
sources = helper + "".join(p.read_text() for p in (ROOT / "src").glob("*.c"))
errors = []

# every option the launcher passes is one the helper accepts
helper_opts = set(re.findall(r'^\s*"(--[a-z]+)":\s*r"', helper, re.M))
for opt in sorted(set(re.findall(r'ADD\("(--[a-z]+)"\)', launcher))):
    if opt not in helper_opts:
        errors.append("the helper does not accept %s" % opt)

# the commands written to the helper's stdin are the ones it reads
for cmd in sorted(set(re.findall(r'cp_write\("([a-z]+)\\n"\)', car))):
    if 'b"%s"' % cmd not in helper:
        errors.append("the helper does not read '%s' from stdin" % cmd)

# every log line the launcher waits for is still printed (or diplay-app waits for it too)
rules = launcher[launcher.index("rules[] = {"):launcher.index("};", launcher.index("rules[] = {"))]
app_needles = set(re.findall(r'^\s*\("([^"]+)",', app, re.M))
for needle in re.findall(r'\{"([^"]+)",', rules):
    # "helper: x" lines are the helper's log("helper: " + msg) / fail(msg) / log("x: ...")
    bare = needle[len("helper: "):] if needle.startswith("helper: ") else needle
    if needle not in app_needles and needle not in sources and bare not in sources:
        errors.append("no one prints the log line '%s'" % needle)

if errors:
    sys.exit("test_launcher_contract: " + "; ".join(errors))
print("test_launcher_contract: ok (%d options, %d log lines)" % (len(helper_opts), len(re.findall(r'\{"', rules))))

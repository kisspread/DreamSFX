"""Check DreamSFX documentation and source references with Python 3.9+, without UE."""
import json
import re
import sys
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]
errors = []


def read(path):
    return path.read_text(encoding="utf-8-sig")


def problem(path, message):
    errors.append(f"{path.relative_to(ROOT).as_posix()}: {message}")


def parse(path, text=None, line=1):
    try:
        return json.loads(read(path) if text is None else text)
    except json.JSONDecodeError as exc:
        problem(path, f"line {line + exc.lineno - 1}: invalid JSON ({exc.msg})")
        return {}


def resolve(page, name):
    # Check actual spelling even on case-insensitive Windows filesystems.
    target = page.parent
    for part in Path(name).parts:
        if part == ".." and target != ROOT:
            target = target.parent
        elif part == ".." or not target.is_dir() or part not in {p.name for p in target.iterdir()}:
            return None
        else:
            target /= part
    return target if target.exists() and target.resolve().is_relative_to(ROOT) else None


def check_page(page, actions):
    text = read(page)
    if re.search(r"(?<![\w/])[A-Za-z]:[/\\](?!/)", text):
        problem(page, "use a portable path or a variable")
    fence = None
    for number, line in enumerate(text.splitlines(), 1):
        if line.strip().startswith("~~~") or line.strip().startswith("```"):
            if fence is None:
                fence, start, content = line.strip()[3:].strip(), number + 1, []
            else:
                if fence in ("json", "jsonl"):
                    examples = content if fence == "jsonl" else ["\n".join(content)]
                    for offset, example in enumerate(examples):
                        if not example.strip() and fence == "jsonl":
                            continue
                        item = parse(page, example, start + offset)
                        if isinstance(item, dict):
                            for req in item.get("requests", [item]):
                                if isinstance(req, dict) and "action" in req and req["action"] not in actions:
                                    problem(page, f"line {start + offset}: unknown action {req['action']}")
                fence = None
        elif fence is not None:
            content.append(line)
        else:
            for href in re.findall(r"\]\(([^)\n]+)\)", line):
                link = urlsplit(href.strip("<>"))
                if link.scheme in ("http", "https", "mailto"):
                    continue
                path = resolve(page, unquote(link.path)) if link.path else page
                if path is None:
                    problem(page, f"line {number}: broken path {href}")
                elif link.fragment and path.suffix == ".md":
                    headings = re.findall(r"^#{1,6}\s+(.+)$", read(path), re.M)
                    slugs = {re.sub(r"[^\w -]", "", h.lower()).replace(" ", "-") for h in headings}
                    if unquote(link.fragment) not in slugs:
                        problem(page, f"line {number}: missing heading {href}")
    if fence is not None:
        problem(page, f"line {start - 1}: unclosed fenced block")


def main():
    manifest = ROOT / "Resources/DreamMCP.json"
    tool = parse(manifest)
    actions = [a["name"] for a in tool.get("actions", [])]
    if not actions or len(set(actions)) != len(actions):
        problem(manifest, "actions must be nonempty and unique")
    for ref in tool.get("reference", []):
        if not resolve(ROOT / "DreamSFX.uplugin", ref["path"]):
            problem(manifest, f"missing reference {ref['path']}")
    modules = parse(ROOT / "DreamSFX.uplugin").get("Modules", [])
    for module in modules:
        name = module["Name"]
        if not resolve(ROOT / "DreamSFX.uplugin", f"Source/{name}/{name}.Build.cs"):
            problem(ROOT / "DreamSFX.uplugin", f"missing build rules for {name}")
    pages = sorted(ROOT.glob("*.md"))
    for folder in ("Docs", ".github"):
        pages.extend(sorted((ROOT / folder).rglob("*.md")))
    for page in pages:
        check_page(page, set(actions) | {"help", "reference"})

    package = ROOT / "Config/FilterPlugin.ini"
    included = set(read(package).splitlines())
    for entry in ("/Docs/...", "/Scripts/...", "/README.md", "/README.zh-CN.md", "/AGENTS.md",
                  "/CLAUDE.md", "/CONTRIBUTING.md", "/CONTRIBUTING.zh-CN.md", "/CHANGELOG.md",
                  "/ThirdPartyNotices.md", "/.github/ISSUE_TEMPLATE/...", "/.github/PULL_REQUEST_TEMPLATE.md"):
        if entry not in included or not (ROOT / entry[1:].removesuffix("...")).exists():
            problem(package, f"missing distribution entry or source {entry}")

    presets = {}
    for path in sorted((ROOT / "Resources/Presets").rglob("*.dsfx")):
        header = next((s for line in read(path).splitlines() if (s := line.partition("#")[0].strip())), "")
        match = re.fullmatch(r"(?:sound\s+([a-z0-9_.-]+)|instance\s+([a-z0-9_.-]+)\s+of\s+([a-z0-9_.-]+))", header)
        if not match:
            problem(path, "missing sound or instance header")
            continue
        name = match[1] or match[2]
        if name in presets:
            problem(path, f"duplicate {name}")
        presets[name] = path, match[3]
    for path, parent in presets.values():
        if parent and (parent not in presets or presets[parent][1]):
            problem(path, f"missing base definition {parent}")

    catalog = ROOT / "Resources/AgentCatalog.json"
    entries = parse(catalog)
    for name in set(entries) - set(presets):
        problem(catalog, f"unknown preset {name}")
    for name, (path, parent) in presets.items():
        if name not in entries and parent not in entries:
            problem(path, f"no catalog entry for {name} or its definition")

    scenarios = sorted((ROOT / "Resources/Scenarios").glob("*.json"))
    for path in scenarios:
        scenario = parse(path)
        if scenario.get("library") not in ("factory", "project") or not scenario.get("sound"):
            problem(path, "expected library and sound")
        elif scenario["library"] == "factory" and scenario["sound"] not in presets:
            problem(path, "unknown factory sound")
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print(f"DreamSFX docs OK: {len(pages)} pages, {len(modules)} modules, {len(actions)} actions, "
          f"{len(presets)} presets, {len(scenarios)} scenarios.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

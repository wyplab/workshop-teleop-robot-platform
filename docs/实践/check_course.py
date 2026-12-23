"""Static check of local inline Markdown links, source ranges and course navigation."""
from pathlib import Path
import re
from urllib.parse import unquote
from functools import lru_cache
import unicodedata
from hashlib import sha256

docs = Path(__file__).resolve().parents[1]
chapters = sorted((docs/"项目课程").glob("[0-9][0-9]-*.md"))
errors = []
counts = dict(links=0, lines=0, headings=0)


@lru_cache(None)
def content(path):
    return path.read_text(encoding="utf-8-sig", errors="replace").splitlines()


def slug(s):
    s = re.sub(r"\[([^\]]+)\]\([^)]+\)",r"\1",s.lower().strip())
    return "".join(c for c in s if c in " -_" or unicodedata.category(c)[0] in "LMN").replace(" ","-")


def check(path):
    fence = False
    targets = []
    for i,line in enumerate(content(path),1):
        if line.lstrip().startswith(("```","~~~")):
            fence = not fence
        if fence:
            continue
        for ref in re.findall(r"\]\(([^)]+)\)",re.sub(r"`[^`]*`","",line)):
            ref = unquote(ref.strip("<>"))
            if re.match(r"^[a-zA-Z]+:",ref):
                continue
            counts["links"]+=1
            name,_,mark=ref.partition("#")
            dest = (path.parent/name).resolve() if name else path
            targets.append(dest)
            problem = ""
            if not dest.exists():
                problem = "missing"
            elif mark:
                m = re.fullmatch(r"L(\d+)(?:-L?(\d+))?",mark)
                if m:
                    counts["lines"]+=1
                    if not 1<=int(m[1])<=int(m[2] or m[1])<=len(content(dest)):
                        problem = "line range"
                else:
                    counts["headings"]+=1
                    anchors={slug(h.lstrip("# ")) for h in content(dest) if h.startswith("#")}
                    if mark not in anchors and not any(f'id="{mark}"' in h for h in content(dest)):
                        problem = "anchor"
            if problem:
                errors.append((path.name,i,problem,ref))
    if fence:
        errors.append((path.name,"unclosed fence"))
    return targets


def check_excerpts():
    # Original logs are mutable. Never overwrite a historical extract during checks.
    excerpt = docs / "实践" / "日志摘录.txt"
    verified = drift = 0
    source = None
    for number, line in enumerate(content(excerpt), 1):
        if not line:
            continue
        if " | SHA256 " in line:
            name, expected = line.split(" | SHA256 ", 1)
            path = (docs.parent / name).resolve()
            if not path.is_relative_to(docs.parent) or not re.fullmatch("[0-9a-f]{64}", expected):
                errors.append(("invalid excerpt header", number))
                source = None
            elif not path.is_file() or sha256(path.read_bytes()).hexdigest() != expected:
                print("SNAPSHOT DRIFT (historical only)", name)
                drift += 1
                source = None
            else:
                source = content(path)
            continue
        if source is not None:
            key, _, text = line.partition(" ")
            if not key.isdecimal() or not 1 <= int(key) <= len(source) or source[int(key)-1] != text:
                errors.append(("excerpt mismatch", number))
            else:
                verified += 1
    print("log excerpt lines verified", verified, "changed or absent source logs", drift)


if __name__=="__main__":
    check_excerpts()
    guide = docs/"项目学习指南.md"
    refs = {p: check(p) for p in sorted(docs.rglob("*.md"))}
    if [int(p.name[:2]) for p in chapters]!=list(range(1,20)):
        errors.append("expected chapters 01..19")
    for i,p in enumerate(chapters):
        required = [guide]+chapters[max(0,i-1):i]+chapters[i+1:i+2]
        if p not in refs[guide] or any(x not in refs[p] for x in required):
            errors.append((p.name,"navigation"))
    print(len(refs),"Markdown files",len(chapters),"chapters",counts)
    for error in errors:
        print(error)
    raise SystemExit(bool(errors))

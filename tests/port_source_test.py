#!/usr/bin/env python3
# What tools/port-source.py makes of a source for Windows
import os, subprocess, sys, tempfile

tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'port-source.py')
SOURCE = {
    'Main.cpp': '''\ufeff#include "STDAFX.H"
#include <sdk\\Thing.h>
#include "Sub\\inner.h"
#include <vector>
#include "generated\\none.h"
DECLARE_SOMETHING("a", "class Page {")
namespace a { namespace b {
// class Page { in a comment
const char* text = "class Page { }"; const char brace = '{'; const char* raw = R"x(Page } ")x";
cfg_int g_kept(id, 1);
struct Before { int page; void Page_() {} };

template <class T>
class Page : public Dialog<Page<T>> {
#define INSIDE 1
    void f() { if (x) { } }
};
class PageImpl : public Base { Page<int> page; };
MACRO_FACTORY(PageImpl)
static factory_t<PageImpl> g_page;
void Page<int>::outside() { g_kept = 1; }
int uses() { return sizeof(Page<int>); }
int after = 2;
} }
''',
    'Sub/Inner.h': '#pragma once\n#include "../stdafx.h"\n', 'stdafx.h': '// \xfc\n', 'tests/t.cpp': 'x', 'notes.txt': 'x', '.git/x.cpp': 'x'}


def run(*a):
    return subprocess.run([sys.executable, tool, *a], capture_output=True, text=True)


with tempfile.TemporaryDirectory() as f:
    src, out, sdk = (os.path.join(f, n) for n in ('source', 'out', 'sdk'))
    for folder, files in ((src, SOURCE), (sdk, {'SDK/thing.h': ''})):
        for name, text in files.items():
            os.makedirs(os.path.dirname(os.path.join(folder, name)), exist_ok=True)
            with open(os.path.join(folder, name), 'w', encoding='utf-8', newline='') as o:
                o.write(text)
    general = [src, out, '--include', '.', '--known', sdk]
    r = run(*general, '--without-class', 'Page', '--without-class', 'PageImpl', '--without-file', 'tests/*')
    assert r.returncode == 0 and r.stdout == 'Main.cpp\n', r
    with open(os.path.join(out, 'Main.cpp'), encoding='utf-8') as i:
        made = i.read()
    lines, before = made.split('\n'), SOURCE['Main.cpp'][1:].split('\n')
    assert lines[0] == f'#line 1 "{src}/Main.cpp"' and len(lines) == len(before) + 1, made
    assert lines[1:6] == ['#include "stdafx.h"', '#include <SDK/thing.h>', '#include "Sub/Inner.h"', '#include <vector>', '#include "generated/none.h"'], made
    gone = {n for n, (a, b) in enumerate(zip(before, lines[1:])) if n > 4 and a != b}
    assert gone == set(range(12, 21)), (gone, made)
    assert all(not lines[n + 1].strip() for n in gone), made
    assert sorted(os.listdir(out)) == ['Main.cpp', 'Sub', 'stdafx.h'], os.listdir(out)
    # Nothing is written again that stays the same, and what is gone goes
    was = os.stat(os.path.join(out, 'stdafx.h')).st_mtime_ns
    os.remove(os.path.join(src, 'Sub/Inner.h'))
    assert run(*general, '--without-file', 'tests/*').returncode == 0
    assert os.stat(os.path.join(out, 'stdafx.h')).st_mtime_ns == was and not os.path.exists(os.path.join(out, 'Sub/Inner.h'))
    # Patches, for what they fit
    patch = os.path.join(f, 'p.patch')
    with open(patch, 'w') as o:
        o.write('--- a/tests/t.cpp\n+++ b/tests/t.cpp\n@@ -1 +1 @@\n-x\n\\ No newline at end of file\n+y\n\\ No newline at end of file\n')
    assert run(*general, '--patch', patch).returncode == 0
    with open(os.path.join(out, 'tests/t.cpp')) as i:
        assert i.read() == f'#line 1 "{src}/tests/t.cpp"\ny'
    with open(os.path.join(src, 'tests/t.cpp'), 'r+') as o:
        assert o.read() == 'x'
        o.seek(0)
        o.write('other')
    for wrong, why in ((['--patch', patch], 'does not fit'), (['--without-class', 'Gone'], 'there is no class Gone'), (['--without-class', 'text'], 'there is no class text'),
                       (['--without-file', 'gone.cpp'], 'there is no gone.cpp')):
        r = run(*general, *wrong)
        assert r.returncode == 1 and why in r.stderr, r
    r = run(src, src)
    assert r.returncode == 1 and 'cannot be where' in r.stderr, r
print('ok   port-source')

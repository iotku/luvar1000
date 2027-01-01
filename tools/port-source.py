#!/usr/bin/env python3
"""Copies the source of a component, made for Windows, into a build folder so that it compiles for Linux. The source itself is only
read. Used by port_component() in native/component/component.cmake, see docs/component-authors.md.

  - #include: "\\" becomes "/", and letters become capital or small as the file's name has them
  - classes that are not wanted, such as settings pages, become empty lines, with all that names them outside of functions
  - patches, if there are any, come first
Lines keep their numbers, and the compiler names the original files."""
import argparse, fnmatch, os, re, shutil, subprocess, sys, tempfile

SOURCES = ('.c', '.cc', '.cpp', '.cxx')
TAKEN = SOURCES + ('.h', '.hh', '.hpp', '.hxx', '.inl', '.inc', '.ipp')


class Problem(Exception):
    pass


def files_in(folder):
    for at, folders, names in os.walk(folder):
        folders[:] = sorted(f for f in folders if not f.startswith('.'))
        for n in sorted(names):
            if n.lower().endswith(TAKEN) and not n.startswith('.'):
                yield os.path.relpath(os.path.join(at, n), folder)


def unwanted(path, patterns):
    path = path.replace(os.sep, '/')
    return any(fnmatch.fnmatchcase(path, p) or path.startswith(p.rstrip('/') + '/') for p in patterns)


# ---- Includes ----

listings = {}


def spelled(folder, path):
    """path as it is on the disk below folder, or None."""
    at, out = folder, []
    for part in path.split('/'):
        if part in ('', '.'):
            continue
        if part != '..':
            if at not in listings:
                try:
                    listings[at] = os.listdir(at)
                except OSError:
                    listings[at] = []
            names = listings[at]
            if part not in names:
                part = next((n for n in sorted(names) if n.lower() == part.lower()), None)
                if part is None:
                    return None
        out.append(part)
        at = os.path.normpath(os.path.join(at, part))
    return '/'.join(out) if os.path.isfile(at) else None


INCLUDE = re.compile(r'^([ \t]*#[ \t]*include[ \t]*)([<"])([^>"\n]+)([>"])', re.M)


def includes(text, folder, folders):
    def better(m):
        path = m[3].replace('\\', '/')
        for f in ([folder] if m[2] == '"' else []) + folders:
            found = spelled(f, path)
            if found:
                path = found
                break
        return m[1] + m[2] + path + m[4]
    return INCLUDE.sub(better, text)


# ---- Classes ----

TOKEN = re.compile(r'''
    (?P<skip>\s+|//(?:\\\n|[^\n])*|/\*.*?\*/)
  | (?P<text>(?:u8|[uUL])?R"(?P<mark>[^()\\\s]{0,16})\(.*?\)(?P=mark)"|(?:u8|[uUL])?"(?:\\.|[^"\\\n])*"|(?:u8|[uUL])?'(?:\\.|[^'\\\n])+')
  | (?P<name>[A-Za-z_]\w*)
  | (?P<number>\.?\d(?:'?[\w.])*)
  | (?P<other>.)''', re.X | re.S)
PREPROCESSOR = re.compile(r'[ \t]*#(?:\\\r?\n|/\*.*?\*/|[^\n])*', re.S)


def tokens(text):
    """(text, begin, end, line) without comments and lines for the preprocessor."""
    at, line, fresh = 0, 1, True
    while at < len(text):
        m = PREPROCESSOR.match(text, at) if fresh else None
        kind = 'skip'
        if not m:
            m = TOKEN.match(text, at)
            kind = m.lastgroup if m.lastgroup != 'mark' else 'text'
        if kind != 'skip':
            yield m[0], at, m.end(), line
            fresh = False
        elif '\n' in m[0]:
            fresh = True
        line += m[0].count('\n')
        at = m.end()


def without(text, classes, path):
    """text with these classes blank, and which of them were there."""
    if not any(re.search(r'\b%s\b' % re.escape(c), text) for c in classes):
        return text, set()
    all_ = list(tokens(text))
    found, blank = set(), []
    i, scopes = 0, 0

    def over(i, opening, closing):  # the token after the bracket that closes the one at i
        depth, begin = 0, i
        while i < len(all_):
            depth += all_[i][0] == opening
            depth -= all_[i][0] == closing
            i += 1
            if not depth:
                return i
        raise Problem(f"{path}:{all_[begin][3]}: this '{opening}' is never closed, so classes cannot be left out of this file. Use PATCHES")

    while i < len(all_):
        word = all_[i][0]
        if word == '}' and scopes:
            scopes -= 1
            i += 1
            continue
        if word in (';', '}'):
            i += 1
            continue
        # One declaration: up to ';', or to the end of the body of a function
        begin, head, inner = i, [], False
        while i < len(all_):
            t = all_[i][0]
            if t == ';':
                i += 1
                break
            if t == '{':
                if head and (head[0] == 'namespace' or head[:2] == ['inline', 'namespace'] or (head[0] == 'extern' and len(head) == 2)):
                    scopes += 1
                    i += 1
                    inner = True
                    break
                i = over(i, '{', '}')
                if ')' in head and not any(k in head for k in ('class', 'struct', 'union', 'enum', '=')) and not (i < len(all_) and all_[i][0] in ('{', ',', 'catch')):
                    break
                continue
            if t == '(':
                end = over(i, '(', ')')
                head += [a[0] for a in all_[i:end]]
                alone = i == begin + 1  # a macro, which may do without ';'
                i = end
                if alone and i < len(all_) and all_[i][3] > all_[i - 1][3] and all_[i][0] not in ('{', ';', ':'):
                    break
                continue
            head.append(t)
            i += 1
        if inner:
            continue
        named = [c for c in classes if c in head]
        if not named:
            continue
        for c in named:
            k = head.index(c)
            if any(h in ('class', 'struct') for h in head[max(0, k - 3):k]) and '{' in (a[0] for a in all_[begin:i]):
                found.add(c)
        blank.append((all_[begin][1], all_[i - 1][2]))
    for a, b in reversed(blank):
        text = text[:a] + re.sub(r'[^\r\n]', ' ', text[a:b]) + text[b:]
    return text, found


# ---- All of it ----

def read(path):
    with open(path, 'rb') as f:
        data = f.read()
    if data[:2] in (b'\xff\xfe', b'\xfe\xff'):
        data = data.decode('utf-16').encode()
    return data.removeprefix(b'\xef\xbb\xbf').decode('latin-1')  # bytes stay as they are, whatever they mean


def port(o):
    source, out = os.path.abspath(o.source), os.path.abspath(o.out)
    if not os.path.isdir(source):
        raise Problem(f'there is no folder {source}')
    if os.path.commonpath([source, out]) == out:
        raise Problem('the copy cannot be where the source is')
    names = [n for n in files_in(source) if not unwanted(n, o.without_file) and os.path.commonpath([os.path.join(source, n), out]) != out]
    for p in o.without_file:
        if not any(unwanted(n, [p]) for n in files_in(source)):
            raise Problem(f'WITHOUT_FILES: there is no {p} in {source}')
    folder = source
    with tempfile.TemporaryDirectory() as passing:
        if o.patch:
            folder = os.path.realpath(passing)
            for n in names:
                os.makedirs(os.path.dirname(os.path.join(folder, n)), exist_ok=True)
                shutil.copyfile(os.path.join(source, n), os.path.join(folder, n))
            for p in o.patch:
                done = subprocess.run(['patch', '-p1', '--forward', '--batch', '--no-backup-if-mismatch', '-i', os.path.abspath(p)], cwd=folder, capture_output=True, text=True)
                if done.returncode:
                    raise Problem(f'{p} does not fit:\n{done.stdout}{done.stderr}')
            names = list(files_in(folder))
        folders = [os.path.normpath(os.path.join(folder, i)) for i in o.include] + [os.path.abspath(k) for k in o.known]
        found, made = set(), {}
        for n in names:
            text = includes(read(os.path.join(folder, n)), os.path.dirname(os.path.join(folder, n)), folders)
            text, here = without(text, o.without_class, n)
            found |= here
            original = os.path.join(source, n).replace('\\', '\\\\').replace('"', '\\"').encode().decode('latin-1')
            made[n] = (f'#line 1 "{original}"\n' + text).encode('latin-1')
    if missing := [c for c in o.without_class if c not in found]:
        raise Problem('WITHOUT_CLASSES: there is no class ' + ', '.join(missing) + f' in {source}. Did it get another name?')
    for n in list(files_in(out)) if os.path.isdir(out) else []:
        if n not in made:
            os.remove(os.path.join(out, n))
    for n, data in made.items():
        to = os.path.join(out, n)
        try:
            with open(to, 'rb') as f:
                if f.read() == data:
                    continue  # nothing to compile again
        except OSError:
            os.makedirs(os.path.dirname(to), exist_ok=True)
        with open(to, 'wb') as f:
            f.write(data)
    return [n for n in made if n.lower().endswith(SOURCES)]


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('source')
    a.add_argument('out')
    a.add_argument('--include', action='append', default=[], help='a folder below the source that the compiler searches')
    a.add_argument('--known', action='append', default=[], help='such a folder elsewhere')
    a.add_argument('--without-class', action='append', default=[])
    a.add_argument('--without-file', action='append', default=[], help='such as tests/*')
    a.add_argument('--patch', action='append', default=[], help='as git diff makes it in the source')
    try:
        print('\n'.join(port(a.parse_args())))  # what is to be compiled
    except Problem as p:
        sys.exit(f'port-source: {p}')


if __name__ == '__main__':
    main()

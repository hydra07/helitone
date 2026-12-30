#!/usr/bin/env python3
"""Whether the translations in pak/lang fit each other and the code:

- first the name of the language, "@ Deutsch"; then a line in English, and below it, after a tab, the translation;
- every language has the same English lines, and each of them is somewhere in src/;
- what is filled in (%s, %d) is the same in both, in the same order, or numbered (%2$s)."""
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
FILLED = re.compile(r'%(?:(\d+)\$)?[-+ #0]*[\d.*]*(?:hh|h|ll|l|z)?([a-zA-Z%])')


def read(path, wrong):
    """{English: translation}"""
    found, english = {}, None
    for number, line in enumerate(path.read_text(encoding='utf-8').split('\n'), 1):
        if line.startswith('\t'):
            if english is None:
                wrong.append(f'{path.name}:{number}: a translation of nothing')
            elif line.strip():
                found[english] = line[1:]
            english = None
        elif line and not line.startswith(('#', '@ ')):
            if english is not None:
                wrong.append(f'{path.name}:{number - 1}: "{english}" has no translation below it')
            if line in found:
                wrong.append(f'{path.name}:{number}: "{line}" is there twice')
            english = line
    return found


def filled(text):
    if '%b' in text or '%m' in text:  # a date: every language has its own way
        return []
    parts = [(int(place) if place else at, kind) for at, (place, kind) in enumerate(((m[1], m[2]) for m in FILLED.finditer(text) if m[2] != '%'), 1)]
    return sorted(parts)


def main():
    wrong = []
    languages = {path: read(path, wrong) for path in sorted((HERE / 'pak/lang').glob('*.txt'))}
    every = set().union(*languages.values())
    code = ''.join(p.read_text(encoding='utf-8') for p in (HERE / 'src').rglob('*.[ch]'))
    code = re.sub(r'"\s*"', '', code)  # a text that goes on in the next line
    code = re.sub(rb'(?:\\x[0-9a-fA-F]{2})+', lambda m: bytes.fromhex(m[0].decode().replace('\\x', '')), code.encode()).decode('utf-8', 'replace')
    for path, texts in languages.items():
        wrong += [f'{path.name}: "{text}" is missing' for text in sorted(every - texts.keys())]
        wrong += [f'{path.name}: "{english}": what is filled in is not the same: "{text}"' for english, text in texts.items() if filled(english) != filled(text)]
    wrong += [f'"{text}" is nowhere in src/' for text in sorted(every) if '"' + text.replace('"', '\\"') + '"' not in code]
    print('\n'.join(wrong) if wrong else f'{len(languages)} languages, {len(every)} texts, nothing wrong')
    return bool(wrong)


if __name__ == '__main__':
    sys.exit(main())

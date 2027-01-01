# Recipes

How two components by other people become native ones without a change in their source, as examples for
[porting others](../../docs/component-authors.md#porting-a-component-of-somebody-else). Nothing of them is here or comes with the player: get the source
from its author, and give its folder.

```bash
git clone https://github.com/phw/foo_listenbrainz2
cmake -S native/recipes/foo_listenbrainz2 -B build-listenbrainz -DCMAKE_BUILD_TYPE=Release -DSOURCE=$PWD/foo_listenbrainz2
cmake --build build-listenbrainz -j$(nproc) --target foo_listenbrainz2-package
```

The file to install is then `build-listenbrainz/foo_listenbrainz2.fb2k-component`.

| Component | Tried with | What it needed |
|---|---|---|
| [foo_listenbrainz2](https://github.com/phw/foo_listenbrainz2) | 939bcd2 | Two classes left out, a description |
| [foo_input_pmd](https://github.com/stuerp/foo_input_pmd) | 632622b | One file left out, one line of C++, a description |

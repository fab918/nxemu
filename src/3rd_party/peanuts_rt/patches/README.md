Changes to upstream's own files, applied by sync.py after each copy. Each one is meant to be
proposed to Peanuts Native, then dropped here once it is in.

- windows-modules.patch: loads a package's native module on Windows, from a
  `modules/windows-x86_64/<title id>.dll` entry of its manifest (built from the module's sources).
- merge-dirty-rects.patch: MergeDirtyRects makes the same merges without rescanning the list
  after each one (a page often hands it 500+ rects: ~300 us down to ~23 us a call in a MK8
  race, same output). It comes from Eden Duo's runtime: to be proposed there first.

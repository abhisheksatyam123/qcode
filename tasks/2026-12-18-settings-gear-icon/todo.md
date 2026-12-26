# Settings gear icon broken
- [x] Root cause: gear path in index.html (rail button + Settings title) corrupted in e6a971d; intact copy in bdc3c12
- [x] Measure broken vs original (90deg symmetry, bbox)
- [x] Restore path in both places, verify in real UI, deploy index.html(+.gz)

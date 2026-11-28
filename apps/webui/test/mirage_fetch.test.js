import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// Mirage WASM fetch script and its pinned hashes (formerly kept in mascot.test.js).
const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../../..');

test('docs/mascot.md and the fetch script pin the same sha256 values', () => {
  const doc = fs.readFileSync(path.join(repo, 'docs/mascot.md'), 'utf8');
  const script = fs.readFileSync(path.join(repo, 'scripts/fetch_mirage_wasm.sh'), 'utf8');
  const hashes = [
    '707341e44776ab0eb8dfc8f6a579ed5ac41e2ffc6419a18012f61619a6dfc70c',
    '6fb6cb41145cd51fd8af97644cd684fbdd434d4d3ce261881df58cbaef5b67f7',
    '4249a0f7515272ff76b9414bec17d7e7daf84b15b66c7fb4f17fce1e66f9f237',
  ];
  for (const h of hashes) {
    assert.ok(doc.includes(h), 'doc has ' + h);
    assert.ok(script.includes(h), 'script has ' + h);
  }
});

test('fetch script: syntax ok, --check fails on an empty directory without creating it', () => {
  const script = path.join(repo, 'scripts/fetch_mirage_wasm.sh');
  const syntax = spawnSync('bash', ['-n', script], { encoding: 'utf8' });
  assert.equal(syntax.status, 0, syntax.stderr);
  const dir = path.join(fs.mkdtempSync(path.join(process.env.TMPDIR || '/tmp', 'mw-')), 'absent');
  const run = spawnSync('bash', [script, '--check', dir], { encoding: 'utf8' });
  assert.equal(run.status, 1);
  assert.match(run.stdout, /MISSING\s+cactus\.js/);
  assert.equal(fs.existsSync(dir), false, '--check must not create the directory');
});

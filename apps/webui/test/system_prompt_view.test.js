// T47.2: /prompt opens a viewer for the exact system prompt the session sends.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { SLASH_COMMANDS, PALETTE_COMMANDS, summarizeSystemPrompt } from '../src/utils.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const APP = fs.readFileSync(path.join(__dirname, '..', 'src', 'app.js'), 'utf8');
const HTML = fs.readFileSync(path.join(__dirname, '..', 'src', 'index.html'), 'utf8');

function fnBody(name) {
  const re = new RegExp('(?:^|\\n)(?:async )?function ' + name + '\\(');
  const m = re.exec(APP);
  assert.ok(m, name + ' not found');
  const open = APP.indexOf('{', m.index);
  let depth = 0;
  for (let i = open; i < APP.length; i++) {
    if (APP[i] === '{') depth++;
    else if (APP[i] === '}') { depth--; if (depth === 0) return APP.slice(m.index, i + 1); }
  }
  throw new Error('unterminated ' + name);
}

test('summarizeSystemPrompt reports chars, tokens, instructions and turn prefix', () => {
  const data = {
    system_prompt: 'x'.repeat(1001),
    turn_prefix: 'reminder',
    instructions: [
      { path: '/home/u/.config/qcode/AGENTS.md', scope: 'global', bytes: 10, truncated: false },
      { path: '/p/AGENTS.md', scope: 'project', bytes: 20, truncated: true }
    ]
  };
  assert.deepEqual(summarizeSystemPrompt(data), {
    chars: 1001,
    approxTokens: 250,
    instructionCount: 2,
    hasTurnPrefix: true
  });
});

test('summarizeSystemPrompt tolerates an empty or missing payload', () => {
  assert.deepEqual(summarizeSystemPrompt({}), {
    chars: 0, approxTokens: 0, instructionCount: 0, hasTurnPrefix: false
  });
  assert.deepEqual(summarizeSystemPrompt(null), {
    chars: 0, approxTokens: 0, instructionCount: 0, hasTurnPrefix: false
  });
  // A non-string turn_prefix (JSON null) does not count as a reminder.
  assert.equal(summarizeSystemPrompt({ system_prompt: '', turn_prefix: null }).hasTurnPrefix, false);
});

test('/prompt is a slash command and has a command-palette entry', () => {
  const slash = SLASH_COMMANDS.find(c => c.name === '/prompt');
  assert.ok(slash, '/prompt missing from SLASH_COMMANDS');
  assert.match(slash.desc, /system prompt/i);
  const palette = PALETTE_COMMANDS.find(c => c.label.toLowerCase().includes('system prompt'));
  assert.ok(palette, 'palette entry missing');
  assert.equal(palette.sublabel, '/prompt');
  assert.match(APP, /case 'prompt': showSystemPromptModal\(\);/);
  assert.match(APP, /case 'prompt_view': showSystemPromptModal\(\);/);
});

test('viewer fetches the session system-prompt endpoint and never sends a chat turn', () => {
  const src = fnBody('showSystemPromptModal');
  assert.match(src, /fetch\('\/session\/' \+ encodeURIComponent\(sid\) \+ '\/system-prompt'/);
  assert.match(src, /summarizeSystemPrompt|systemPromptMetaHtml/);
  assert.match(src, /This server does not support viewing the system prompt yet\./);
  assert.match(src, /Session not found on the server\./);
  assert.match(src, /Could not load the system prompt \(HTTP '/);
  // The viewer is reached from handleSlashCommand, which sendMessage calls
  // before POSTing, so typing /prompt cannot create a user message.
  assert.match(APP, /if \(attachments\.length === 0 && typed\.startsWith\('\/'\)\) \{[\s\S]*?handleSlashCommand\(typed\);\n\s*return;/);
});

test('viewer modal has instructions, collapsible prompt sections, copy and close', () => {
  const body = fnBody('systemPromptBodyHtml');
  assert.match(body, /Instructions/);
  assert.match(body, /<details class="sp-section" open>/);
  assert.match(body, /System prompt/);
  assert.match(body, /Per-turn reminder/);
  assert.match(body, /data-target="system"/);
  assert.match(body, /data-target="turn"/);
  assert.match(body, /esc\(prompt\)/);
  assert.match(body, /esc\(turnPrefix\)/);
  const instructions = fnBody('systemPromptInstructionsHtml');
  assert.match(instructions, /No AGENTS\.md \/ CLAUDE\.md \/ config instructions loaded\./);
  assert.match(instructions, /~\/\.config\/qcode\/AGENTS\.md/);
  assert.match(instructions, /opencode\.json "instructions"/);
  assert.match(instructions, /truncated/);
  assert.match(fnBody('bindSystemPromptModal'), /copyText\(/);
  // T48.1: prompt parts list (name + built-in badge or override path).
  assert.match(body, /systemPromptPartsHtml\(data\.prompt_parts\)/);
  assert.ok(body.indexOf('systemPromptPartsHtml') < body.indexOf('Instructions'),
    'prompt parts are listed above Instructions');
  const parts = fnBody('systemPromptPartsHtml');
  assert.match(parts, /Prompt parts/);
  assert.match(parts, /sp-part-builtin/);
  assert.match(parts, /built-in/);
  assert.match(parts, /esc\(source\)/);
  assert.match(parts, /sp-part-source/);
  assert.match(parts, /if \(!Array\.isArray\(parts\) \|\| parts\.length === 0\) return '';/);
  assert.match(APP, /id="sp-close">Close<\/button>/);
  // Escape is handled by the shared modal keydown handler (closeModal).
  assert.match(APP, /if \(isModalOpen\(\)\) \{\n\s*e\.preventDefault\(\);\n\s*e\.stopPropagation\(\);\n\s*closeModal\(\);/);
});

test('Settings exposes a View system prompt button wired to the same modal', () => {
  assert.match(HTML, /id="settings-view-prompt-btn"/);
  assert.match(HTML, /View system prompt/);
  assert.match(APP, /settingsViewPromptBtn\.addEventListener\('click'/);
  assert.match(fnBody('showSystemPromptModal'), /state\.sessionId/);
});

test('summarizeSystemPrompt prefers server approx_tokens_total when provided', () => {
  const data = {
    system_prompt: 'x'.repeat(100),
    approx_tokens_total: 42,
    instructions: []
  };
  assert.equal(summarizeSystemPrompt(data).approxTokens, 42);
});

test('viewer renders ~N tokens for prompt parts, instructions, and total meta', () => {
  const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'
  }[c]));
  const formatNumber = (n) => Number(n).toLocaleString('en-US');
  const formatBytes = (b) => b + ' B';
  const formatAgentModeTitle = (m) => m || 'Normal';
  const stripTags = (s) => String(s || '');
  const state = { agentMode: 'orchestrator', sessionWorkspace: '/w' };

  const partsFn = new Function('esc', 'formatNumber', 'return (' + fnBody('systemPromptPartsHtml') + ')')(esc, formatNumber);
  const insFn = new Function('esc', 'formatNumber', 'formatBytes', 'return (' + fnBody('systemPromptInstructionsHtml') + ')')(esc, formatNumber, formatBytes);
  const metaFn = new Function('esc', 'formatNumber', 'summarizeSystemPrompt', 'formatAgentModeTitle', 'stripTags', 'state',
    'return (' + fnBody('systemPromptMetaHtml') + ')')(esc, formatNumber, summarizeSystemPrompt, formatAgentModeTitle, stripTags, state);

  const partsHtml = partsFn([
    { name: 'orchestrator', source: 'builtin', approx_tokens: 1234 },
    { name: 'legacy', source: 'builtin' }
  ]);
  assert.match(partsHtml, /~1,234 tokens/);
  assert.match(partsHtml, /sp-part-tokens/);

  const insHtml = insFn([
    { path: '/p/AGENTS.md', scope: 'project', bytes: 400, approx_tokens: 100, truncated: false }
  ]);
  assert.match(insHtml, /~100 tokens/);
  assert.match(insHtml, /sp-ins-tokens/);

  const metaHtml = metaFn({
    agent_mode: 'orchestrator',
    workspace: '/w',
    system_prompt: 'abcd',
    approx_tokens_total: 999
  });
  assert.match(metaHtml, /~999 tokens/);
});

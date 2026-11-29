// Spiddy's personality: a voice and mood layer that is separate from the assistant's.
// The assistant writes the answer; Spiddy comments on the work. Pure functions only.
//
// Design rules:
//  - Kid-hero energy: short, warm, a little cocky, never mean.
//  - Spiddy never claims credit for the assistant's work and never pretends to be a person.
//  - One line at a time. The caption is 1.5rem of space, not a paragraph.
//  - No borrowed slogans or catchphrases: everything here is original.

// Each list is rotated by a stable hash, so the same event always says the same thing
// (no flicker when a message re-renders) but different events vary.
// Only the kinds still used by product code are kept: `look` (app.js image attachment copy)
// and `idle` (the fallback for unknown kinds).
export const VOICE = {
  idle: [
    'Just hanging out.',
    'Ceiling inspection: all clear.',
    'I can wait. I have webs.',
    'Idle. Suspiciously idle.',
  ],
  look: [
    'Let me take a look.',
    'Ooh, an image. Zooming in.',
    'Eight eyes, one screenshot. On it.',
    'Looking. Carefully.',
  ],
};

function hash(str) {
  let h = 0;
  for (const ch of String(str || '')) h = (h * 31 + ch.charCodeAt(0)) >>> 0;
  return h;
}

// Pick a line for a voice kind. `seed` makes the choice stable for the same event.
export function lineFor(kind, seed = '') {
  const list = VOICE[kind] || VOICE.idle;
  return list[hash(seed) % list.length];
}

// Spiddy hero helpers shared by the 3D mascot (hero3d.js) and the roaming chat mascot (roam.js).
// Pure functions only (no DOM access) so they can be imported and tested directly.

// Whole-character routine names. roam.js draws its acts from this list.
export const HERO_ACTS = ['run', 'swing', 'crawl', 'thwip', 'backflip', 'dance', 'sit', 'peek',
  'hero', 'cheer', 'salute', 'sneak', 'moonwalk', 'nap', 'spin', 'wave',
  'hang', 'glide', 'batarang', 'brood', 'flight', 'unibeam', 'smash', 'thunderclap',
  'rage', 'leap', 'masterbuild', 'rock'];

const POSE_EMOTION = { intro: 'happy', think: 'focused', computer: 'focused', phone: 'happy', tools: 'focused', build: 'proud' };

// Emotion from the latest tool outcome: a failure looks worried, a success looks happy,
// a running tool looks focused, otherwise the pose's default.
export function heroEmotionForToolEvents(toolEvents) {
  const list = Array.isArray(toolEvents) ? toolEvents.filter(Boolean) : [];
  const last = list[list.length - 1];
  if (last && last.status === 'error') return 'worried';
  if (last && last.status === 'success') return 'happy';
  if (last && last.status === 'running') return 'focused';
  return POSE_EMOTION.think;
}

// Tool name -> pose. Unknown tools fall back to 'tools'.
const TOOL_POSES = {
  read: 'computer', grep: 'computer', glob: 'computer', ls: 'computer',
  search: 'computer',
  websearch: 'phone', web_search: 'phone', webfetch: 'phone', web_fetch: 'phone',
  bash: 'tools', shell: 'tools', run_command: 'tools',
  edit: 'build', write: 'build', multiedit: 'build', apply_patch: 'build', patch: 'build',
  task: 'build', dispatch_agent: 'build',
};

export function heroPoseForTool(toolName) {
  const key = String(toolName || '').toLowerCase();
  return TOOL_POSES[key] || 'tools';
}

// The most recent running tool sets the pose. No running tool means Spiddy is thinking.
export function heroPoseForToolEvents(toolEvents) {
  const running = (Array.isArray(toolEvents) ? toolEvents : []).filter(t => t && t.status === 'running');
  if (running.length === 0) return 'think';
  return heroPoseForTool(running[running.length - 1].tool_name);
}

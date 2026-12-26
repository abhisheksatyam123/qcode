function formatContextTokens(tokens) {
  if (!tokens || tokens <= 0) return '';
  if (tokens >= 1000000) return (tokens / 1000000).toFixed(tokens % 1000000 === 0 ? 0 : 1) + 'M';
  if (tokens >= 1000) return Math.round(tokens / 1000) + 'k';
  return String(tokens);
}

// Model shown by Session Stats. The session's current selection (updated on
// every model switch) wins over the server-stored model, which the server only
// persists on the next generate. Falls back to the stored values otherwise.
export function statsModelLabel(data, session) {
  const d = data || {};
  const s = session || {};
  if (s.model) {
    const provider = s.provider || (s.model === d.model ? (d.provider || '') : '');
    return { provider, model: s.model };
  }
  return { provider: d.provider || '', model: d.model || '' };
}


// ── Per-model thinking levels ──
// The server describes each model's thinking support with `reasoning` (bool),
// `reasoning_efforts` (ordered ids), `reasoning_default`, and optionally
// `thinking_allow_off` (bool) and `variants` ([{id,label,description}]).
// These helpers turn that description into picker/select entries and keep a
// previously chosen level valid when the model changes.

const THINKING_DESCRIPTIONS = {
  off: 'No thinking trace',
  minimal: 'Barely any reasoning',
  low: 'Fast, light reasoning',
  medium: 'Balanced',
  high: 'Deep reasoning',
  xhigh: 'Deeper than high',
  max: 'Maximum effort',
  ultra: 'Max effort + think-harder instruction'
};

// "xhigh" → "X-High"; unknown ids still get a readable label.
function thinkingLevelLabel(id) {
  const s = String(id == null ? '' : id);
  if (!s) return '';
  if (s.toLowerCase() === 'xhigh') return 'X-High';
  return s.split(/[-_\s]+/).map(part => capitalize(part)).join('-');
}

function thinkingLevelDescription(id) {
  return THINKING_DESCRIPTIONS[String(id || '')] || '';
}

// Ordered levels for a model. The synthetic `off` level comes first only when
// the model reasons and the API accepts thinking off (allow_off defaults true;
// anthropic models set it false). Non-reasoning models return [].
export function thinkingLevelsFor(model) {
  if (!model || !model.reasoning) return [];
  const variants = Array.isArray(model.variants) ? model.variants.filter(v => v && v.id) : [];
  // reasoning_efforts owns the ids and their order; variants only add labels
  // and descriptions (a partial variants list must not hide levels).
  const byId = new Map(variants.map(v => [String(v.id), v]));
  const ids = Array.isArray(model.reasoning_efforts) && model.reasoning_efforts.length
    ? model.reasoning_efforts
    : (variants.length ? variants.map(v => v.id) : ['low', 'medium', 'high']);
  const source = ids.map(id => byId.get(String(id)) || String(id));
  const levels = [];
  const seen = new Set();
  for (const v of source) {
    const id = String(typeof v === 'string' ? v : v.id);
    if (!id || seen.has(id)) continue;
    seen.add(id);
    levels.push({
      id,
      label: (v && v.label) ? String(v.label) : thinkingLevelLabel(id),
      description: (v && v.description) ? String(v.description) : thinkingLevelDescription(id)
    });
  }
  // A server variant list may already mention off; the synthetic entry is
  // canonical, and a model that rejects off never exposes it.
  const supported = levels.filter(l => l.id !== 'off');
  if (model.thinking_allow_off === false) return supported;
  return [{ id: 'off', label: 'Off', description: thinkingLevelDescription('off') }, ...supported];
}

// Keep `current` when the model supports it; otherwise use the model default,
// then medium, then the middle supported level. Non-reasoning models → 'off'.
export function clampThinkingLevel(current, model) {
  const levels = thinkingLevelsFor(model);
  if (!levels.length) return 'off';
  const ids = levels.map(l => l.id);
  if (ids.includes(current)) return current;
  const def = model && model.reasoning_default;
  if (def && ids.includes(def)) return def;
  if (ids.includes('medium')) return 'medium';
  const on = levels.filter(l => l.id !== 'off');
  if (!on.length) return 'off';
  return on[Math.floor(on.length / 2)].id;
}

export function modelTypeBadges(model) {
  const badges = [];
  if (!model) return badges;
  // `icon` / `compact` render as small glyphs so the model name keeps the row;
  // `text` stays for filtering ("vision", "free", "ctx") and `label` for tooltips.
  if (model.reasoning) badges.push({ type: 'reasoning', text: '🧠 Reasoning', icon: 'brain', label: 'Reasoning' });
  if (model.vision) badges.push({ type: 'vision', text: '👁 Vision', icon: 'eye', label: 'Vision (image input)' });
  if (model.is_free) badges.push({ type: 'free', text: '🆓 Free', icon: 'gift', label: 'Free' });
  if (model.context_window > 0) {
    const ctx = formatContextTokens(model.context_window);
    badges.push({ type: 'ctx', text: ctx + ' ctx', compact: ctx, label: ctx + ' token context window' });
  }
  return badges;
}

// qcode-webui utils — pure functions, no DOM. Imported by app.js.

export function fuzzyScore(query, text) {
  query = query.toLowerCase();
  text = text.toLowerCase();
  if (!query) return 0;            // empty query -> keep all items
  let qi = 0, score = 0, prev = -2;
  for (let ti = 0; ti < text.length && qi < query.length; ti++) {
    if (text[ti] === query[qi]) {
      score += 1;
      if (ti === prev + 1) score += 2;                       // consecutive
      const c = text[ti - 1];
      if (ti === 0 || c === ' ' || c === '/' || c === '-' || c === '_' || c === '.') score += 3; // word start
      prev = ti;
      qi++;
    }
  }
  return qi === query.length ? score : -1;  // -1 => not a subsequence
}

export function fuzzyFilter(query, items) {
  if (!query) return items.slice();
  const out = [];
  for (const it of items) {
    const badgeText = it.badges ? it.badges.map(b => b.text).join(' ') : '';
    const hay = [it.label, it.sublabel || '', it.hint || '', it.category || '', it.workspace || '', badgeText].join(' ');
    const s = fuzzyScore(query, hay);
    if (s >= 0) out.push({ it, s });
  }
  out.sort((a, b) => b.s - a.s);
  return out.map(x => x.it);
}

export function shortPath(p) {
  if (!p) return '';
  return p.length > 30 ? '…' + p.slice(-28) : p;
}

export function formatBytes(n) {
  if (n < 1024) return n + ' B';
  if (n < 1024 * 1024) return (n / 1024).toFixed(1) + ' KB';
  return (n / (1024 * 1024)).toFixed(1) + ' MB';
}

export function formatMs(ms) {
  ms = Number(ms) || 0;
  if (ms < 1000) return ms.toFixed(0) + ' ms';
  const s = ms / 1000;
  if (s < 60) return s.toFixed(1) + ' s';
  const m = Math.floor(s / 60);
  return m + 'm ' + (s % 60).toFixed(0) + 's';
}

export function formatNumber(n) {
  const num = Number(n) || 0;
  return num.toLocaleString();
}

// USD for session costs: sub-cent precision below $100 ($0.0123).
export function formatUsd(n) {
  const v = Number(n) || 0;
  return '$' + (v >= 100 ? v.toFixed(2) : v.toFixed(4));
}

// Cost lines for the Stats tab from /session/<id>/stats `usage`. Every call
// was priced at its own model's opencode.json rates when it ran, so the
// total survives model switches; legacy sessions carry an estimate flag.
export function usageCostSummary(usage) {
  const u = usage || {};
  const c = u.session_cost || {};
  const calls = Number(u.model_calls) || 0;
  const unpriced = Number(c.unpriced_calls) || 0;
  const legacy = Number(c.legacy_calls) || 0;
  const out = {
    available: !!c.available,
    estimated: !!c.estimated,
    total: Number(c.total) || 0,
    parts: [
      { label: 'Input (uncached)', value: Number(c.input) || 0 },
      { label: 'Cache read', value: Number(c.cache_read) || 0 },
      { label: 'Cache write', value: Number(c.cache_write) || 0 },
      { label: 'Output', value: Number(c.output) || 0 },
    ],
    notes: [],
  };
  if (out.estimated) {
    out.notes.push("Estimate at the current model's price (recorded before per-call pricing).");
  }
  if (unpriced > 0) {
    out.notes.push(unpriced + ' call' + (unpriced === 1 ? '' : 's') +
      ' on models without a price ' + (unpriced === 1 ? 'is' : 'are') + ' not included.');
  }
  if (legacy > 0 && !out.estimated) {
    out.notes.push(legacy + ' earlier call' + (legacy === 1 ? '' : 's') +
      ' predate' + (legacy === 1 ? 's' : '') + ' per-call pricing and ' +
      (legacy === 1 ? 'is' : 'are') + ' not included.');
  }
  if (!out.available && calls > 0 && !unpriced && !legacy) {
    out.notes.push('No price configured: add cost.input/output/cache_read/cache_write to opencode.json.');
  }
  return out;
}

// Per-model rows ("provider/model") from usage.by_model, most expensive first.
function usageModelRows(usage) {
  const byModel = (usage && usage.by_model) || {};
  return Object.keys(byModel).map((key) => {
    const m = byModel[key] || {};
    const cost = m.cost || {};
    return {
      key,
      calls: Number(m.calls) || 0,
      inputTokens: Number(m.input_tokens) || 0,
      cacheReadTokens: Number(m.cache_read_tokens) || 0,
      outputTokens: Number(m.output_tokens) || 0,
      priced: !!cost.priced,
      cost: Number(cost.total) || 0,
      unpricedCalls: Number(m.unpriced_calls) || 0,
    };
  }).sort((a, b) => (b.cost - a.cost) || (b.calls - a.calls) || a.key.localeCompare(b.key));
}

// Per-call usage from /session/<id>/stats: cost (each call at its own
// model's opencode.json prices), billed input with the prompt-cache split,
// context in use, latency, and the model's configured limits/prices.
export function renderUsageSections(data, opts = {}) {
  const u = data.usage || {};
  const calls = Number(u.model_calls) || 0;
  const mi = data.model_info || null;
  const ctx = data.context || {};
  const cost = usageCostSummary(u);
  const rows = usageModelRows(u);
  const pct = (part, whole) => (whole > 0 ? Math.max(0, Math.min(100, (part / whole) * 100)) : 0);
  // One decimal below 10% so a large window does not read as an empty 0%.
  const pctLabel = (v) => (v > 0 && v < 10 ? v.toFixed(1) : v.toFixed(0)) + '%';
  const detail = (label, value) =>
    `<div class="stat-detail-item"><span class="detail-label">${esc(label)}</span><span class="detail-val">${esc(value)}</span></div>`;

  const input = Number(u.input_tokens) || 0;
  const cacheRead = Number(u.cache_read_tokens) || 0;
  const cacheWrite = Number(u.cache_write_tokens) || 0;
  const uncached = Number(u.uncached_input_tokens) || Math.max(0, input - cacheRead - cacheWrite);
  const output = Number(u.output_tokens) || 0;
  const thinking = Number(u.reasoning_tokens) || 0;
  const hit = Number(u.cache_hit_pct) || 0;
  const tokPerS = Number(u.output_tok_per_s) || 0;
  const ctxWindow = Number(ctx.window) || 0;
  const used = Number(ctx.used) || 0;

  const costValue = cost.available ? formatUsd(cost.total) : '—';
  // Delegated work is billed in child sessions; /stats rolls it up.
  const sub = data.subagents || null;
  const subSessions = sub ? Number(sub.sessions) || 0 : 0;
  const subCost = subSessions > 0 ? usageCostSummary(sub) : null;
  const subLine = subSessions > 0
    ? `<div class="stat-subtext">+ ${esc(subCost.available ? formatUsd(subCost.total) : 'unpriced')} in ${esc(String(subSessions))} subagent session${subSessions === 1 ? '' : 's'}</div>`
    : '';
  const costSub = cost.available
    ? (cost.estimated ? 'estimate · current model price' : 'each call at its model price')
    : (calls > 0 ? 'no price configured' : 'no model calls yet');
  const kpis = `
      <div class="stat-grid stats-kpi-grid">
        <div class="stat-card kpi-card cost">
          <div class="stat-card-header">
            <span class="stat-label">Session Cost</span>
          </div>
          <div class="stat-value accent">${esc(costValue)}</div>
          <div class="stat-subtext">${esc(costSub)}</div>
          ${subLine}
        </div>
        <div class="stat-card kpi-card calls">
          <div class="stat-card-header">
            <span class="stat-label">Model Calls</span>
          </div>
          <div class="stat-value">${esc(formatNumber(calls))}</div>
          <div class="stat-subtext">${calls > 0 ? 'avg ' + esc(formatMs(u.avg_call_ms)) + ' · ' + esc(tokPerS.toFixed(1)) + ' tok/s' : 'none recorded'}</div>
        </div>
        <div class="stat-card kpi-card cache">
          <div class="stat-card-header">
            <span class="stat-label">Prompt Cache Hit</span>
          </div>
          <div class="stat-value">${input > 0 ? esc(hit.toFixed(0)) + '%' : '—'}</div>
          <div class="stat-subtext">${esc(formatNumber(cacheRead))} of ${esc(formatNumber(input))} input tokens</div>
        </div>
        <div class="stat-card kpi-card context">
          <div class="stat-card-header">
            <span class="stat-label">Context In Use</span>
          </div>
          <div class="stat-value">${ctxWindow > 0 ? esc(pctLabel(pct(used, ctxWindow))) : esc(formatNumber(used))}</div>
          <div class="stat-subtext">${ctxWindow > 0 ? esc(formatNumber(used)) + ' / ' + esc(formatNumber(ctxWindow)) + ' tokens' : 'window unknown: set limit.context'}</div>
        </div>
      </div>`;

  if (calls === 0) {
    return (opts.hideKpis ? "" : kpis) + `
      <div class="stat-card section-card">
        <div class="stats-note">Per-call input, cache and cost figures start with this session's next model call.</div>
      </div>`;
  }

  const usedPct = pct(uncached, input), readPct = pct(cacheRead, input), writePct = pct(cacheWrite, input);
  const tokens = `
        <div class="stat-card section-card">
          <div class="stat-section-header">
            <div class="stat-section-title-wrap">
              <span class="stat-section-title">Tokens &amp; prompt cache</span>
            </div>
          </div>
          <div class="stat-progress-container">
            <div class="stat-progress-bar" title="Billed input: uncached / cache read / cache write">
              <div class="stat-progress-segment uncached" style="width: ${usedPct}%"></div>
              <div class="stat-progress-segment cache-read" style="width: ${readPct}%"></div>
              <div class="stat-progress-segment cache-write" style="width: ${writePct}%"></div>
            </div>
            <div class="stat-progress-legend">
              <div class="stat-legend-item"><span class="legend-dot uncached"></span><span class="legend-label">Uncached</span></div>
              <div class="stat-legend-item"><span class="legend-dot cache-read"></span><span class="legend-label">Cache read</span></div>
              <div class="stat-legend-item"><span class="legend-dot cache-write"></span><span class="legend-label">Cache write</span></div>
            </div>
          </div>
          <div class="stat-details-list">
            ${detail('Input (billed)', formatNumber(input))}
            ${detail('Uncached', formatNumber(uncached))}
            ${detail('Cache read', formatNumber(cacheRead) + ' (' + hit.toFixed(0) + '% hit)')}
            ${detail('Cache write', formatNumber(cacheWrite))}
            ${detail('Output', formatNumber(output))}
            ${detail('Thinking (in output)', formatNumber(thinking))}
          </div>
        </div>`;

  const costParts = cost.available
    ? cost.parts.map((part) => detail(part.label, formatUsd(part.value))).join('')
    : '';
  const notes = cost.notes.map((n) => `<div class="stats-note">${esc(n)}</div>`).join('');
  const modelTable = rows.length ? `
          <table class="stats-model-table">
            <thead><tr><th>Model</th><th class="num">Calls</th><th class="num">In</th><th class="num">Out</th><th class="num">Cost</th></tr></thead>
            <tbody>
              ${rows.map((r) => `<tr>
                <td class="model">${esc(r.key)}</td>
                <td class="num" data-label="Calls">${esc(formatNumber(r.calls))}</td>
                <td class="num" data-label="In">${esc(formatNumber(r.inputTokens))}</td>
                <td class="num" data-label="Out">${esc(formatNumber(r.outputTokens))}</td>
                <td class="num" data-label="Cost">${r.priced ? esc(formatUsd(r.cost)) + (r.unpricedCalls ? ' +' + esc(String(r.unpricedCalls)) + ' unpriced' : '') : 'no price'}</td>
              </tr>`).join('')}
            </tbody>
          </table>` : '';
  const costCard = `
        <div class="stat-card section-card">
          <div class="stat-section-header">
            <div class="stat-section-title-wrap">
              <span class="stat-section-title">Cost</span>
            </div>
            <span class="stat-section-badge">${esc(costValue)}</span>
          </div>
          <div class="stat-details-list">${costParts}</div>
          ${notes}
          ${modelTable}
        </div>`;

  const lastEffort = u.last_effort || 'off';
  const effortLine = u.last_variant && u.last_variant !== lastEffort
    ? u.last_variant + ' → effort ' + lastEffort : lastEffort;
  const latency = `
        <div class="stat-card section-card">
          <div class="stat-section-header">
            <div class="stat-section-title-wrap">
              <span class="stat-section-title">Latency</span>
            </div>
          </div>
          <div class="stat-details-list">
            ${detail('Avg call', formatMs(u.avg_call_ms))}
            ${detail('Avg first token', u.avg_ttft_ms == null ? '—' : formatMs(u.avg_ttft_ms))}
            ${detail('Last call', formatMs(u.model_ms_last) + (Number(u.ttft_ms_last) >= 0 ? ' (first token ' + formatMs(u.ttft_ms_last) + ')' : ''))}
            ${detail('Slowest call', formatMs(u.model_ms_max))}
            ${detail('Output speed', tokPerS.toFixed(1) + ' tok/s')}
            ${detail('Total model time', formatMs(u.model_ms_total))}
            ${detail('Last effort sent', effortLine)}
          </div>
        </div>`;

  let config = '';
  if (mi) {
    const c = mi.cost || {};
    const rate = (v) => '$' + (Number(v) || 0).toFixed(Number(v) < 1 ? 3 : 2);
    const prices = (Number(c.input) > 0 || Number(c.output) > 0)
      ? rate(c.input) + ' in · ' + rate(c.output) + ' out' +
        (Number(c.cache_read) > 0 ? ' · ' + rate(c.cache_read) + ' cache read' : '') +
        (Number(c.cache_write) > 0 ? ' · ' + rate(c.cache_write) + ' cache write' : '')
      : 'not set (opencode.json cost)';
    const th = mi.thinking || {};
    const thinkingLine = th.type ? th.type + (th.display ? ' (' + th.display + ')' : '') + (th.allow_off === false ? ' · always on' : '') : 'default';
    config = `
        <div class="stat-card section-card">
          <div class="stat-section-header">
            <div class="stat-section-title-wrap">
              <span class="stat-section-title">Model configuration</span>
            </div>
          </div>
          <div class="stat-details-list">
            ${detail('Model', mi.name || mi.id || '—')}
            ${detail('Context window', Number(mi.context_window) > 0 ? formatNumber(mi.context_window) + ' tokens' : 'unknown (set limit.context)')}
            ${detail('Output limit', Number(mi.output_limit) > 0 ? formatNumber(mi.output_limit) + ' tokens' : 'not set')}
            ${detail('Default max_tokens', Number(mi.max_tokens) > 0 ? formatNumber(mi.max_tokens) : (Number(mi.output_limit) > 0 ? formatNumber(mi.output_limit) + ' (limit.output)' : 'provider default'))}
            ${detail('Price / 1M tokens', prices)}
            ${detail('Thinking', thinkingLine)}
            ${detail('Variants', (mi.variants || []).join(', ') || '—')}
          </div>
        </div>`;
  }

  return (opts.hideKpis ? "" : kpis) + `
      <div class="stats-two-col-grid">${tokens}${costCard}</div>
      <div class="stats-two-col-grid">${latency}${config}</div>`;
}

// ── Subscription usage limits (Antigravity, Codex, Anthropic, OpenCode Go, OpenCode Zen) ──

function limitPercentText(value) {
  const n = Math.max(0, Math.min(100, Number(value) || 0));
  if (n >= 100) return '100%';
  const rounded = Math.round(n * 10) / 10;
  return (Number.isInteger(rounded) ? String(rounded) : rounded.toFixed(1)) + '%';
}

function limitResetText(resetsAt, usedPercent) {
  if (!resetsAt) return usedPercent > 0 ? 'Reset time unavailable' : 'No active window';
  const ts = new Date(resetsAt).getTime();
  if (!Number.isFinite(ts)) return usedPercent > 0 ? 'Reset time unavailable' : 'No active window';
  const diff = ts - Date.now();
  if (diff <= 0) return 'Resetting now';
  let rel;
  if (diff < 60e3) {
    rel = 'Resets in <1m';
  } else {
    const totalMin = Math.floor(diff / 60e3);
    if (totalMin < 60) {
      rel = `Resets in ${totalMin}m`;
    } else {
      const totalHours = Math.floor(totalMin / 60);
      const mins = totalMin % 60;
      if (totalHours < 24) {
        rel = `Resets in ${totalHours}h${mins ? ' ' + mins + 'm' : ''}`;
      } else {
        const days = Math.floor(totalHours / 24);
        const hours = totalHours % 24;
        rel = `Resets in ${days}d${hours ? ' ' + hours + 'h' : ''}`;
      }
    }
  }
  let exact = '';
  try {
    exact = new Date(ts).toLocaleString(undefined, {
      month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit'
    });
  } catch (_) {}
  return exact ? `${rel} · ${exact}` : rel;
}

function renderLimitWindow(w) {
  const used = Math.max(0, Math.min(100, Number(w && w.used_percent) || 0));
  const label = (w && w.label) || (w && w.kind === 'weekly' ? 'Weekly limit' : (w && w.kind === 'monthly' ? 'Monthly limit' : (w && w.kind === 'rolling' ? 'Rolling limit' : (w && w.kind === 'daily' ? 'Daily limit' : '5-hour limit'))));
  const cls = used > 85 ? 'danger' : used > 60 ? 'warning' : 'ok';
  const resetText = limitResetText(w && w.resets_at, used);
  const resetTitle = w && w.description ? ` title="${esc(w.description)}"` : '';
  return `
        <div class="provider-limit-window">
          <div class="provider-limit-window-top">
            <span class="provider-limit-window-label">${esc(label)}</span>
            <span class="provider-limit-window-usage ${cls}">${esc(limitPercentText(used))} used</span>
          </div>
          <div class="stats-context-track provider-limit-track" role="progressbar" aria-label="${esc(label)} usage" aria-valuenow="${used.toFixed(0)}" aria-valuemin="0" aria-valuemax="100">
            <div class="stats-context-bar ${cls}" style="width: ${used}%"></div>
          </div>
          <div class="provider-limit-reset"${resetTitle}>${esc(resetText)}</div>
        </div>`;
}

function renderProviderLimitCard(p) {
  const status = p && p.status ? p.status : 'ok';
  const id = (p && p.id) || '';
  const name = (p && (p.name || p.id)) || 'Provider';
  const plan = p && p.plan
    ? `<span class="provider-limit-plan">${esc(p.plan)}</span>`
    : '';
  let body;
  if (status === 'unauthenticated') {
    body = `<div class="provider-limit-status">${esc(p.error || 'Not signed in')}</div>`;
  } else if (status !== 'ok') {
    body = `<div class="provider-limit-status error">${esc(p.error || 'Could not load limits')}</div>`;
  } else {
    const groups = p && Array.isArray(p.groups) ? p.groups : [];
    const groupsHtml = groups.map((g) => {
      const windows = g && Array.isArray(g.windows) ? g.windows : [];
      if (!windows.length) return '';
      const title = g.name
        ? `<div class="provider-limit-group-title"${g.description ? ` title="${esc(g.description)}"` : ''}>${esc(g.name)}</div>`
        : '';
      return `<div class="provider-limit-group">${title}${windows.map(renderLimitWindow).join('')}</div>`;
    }).filter(Boolean).join('');
    const noteHtml = p && p.note
      ? `<div class="provider-limit-status">${esc(p.note)}</div>`
      : '';
    body = groupsHtml
      ? groupsHtml + noteHtml
      : (noteHtml || '<div class="provider-limit-status">No limit data available</div>');
  }
  return `
      <article class="provider-limit-card provider-${esc(id)}">
        <div class="provider-limit-head">
          <span class="provider-limit-dot" aria-hidden="true"></span>
          <span class="provider-limit-name">${esc(name)}</span>
          ${plan}
        </div>
        ${body}
      </article>`;
}

const LIMIT_SKELETON_PROVIDERS = [
  { id: 'antigravity', name: 'Antigravity' },
  { id: 'codex', name: 'OpenAI / Codex' },
  { id: 'anthropic', name: 'Anthropic' },
  { id: 'opencode', name: 'OpenCode Zen' },
  { id: 'opencode-go', name: 'OpenCode Go' },
];

function renderProviderLimitsSkeleton() {
  return LIMIT_SKELETON_PROVIDERS.map((p) => `
      <article class="provider-limit-card provider-limit-skeleton provider-${p.id}">
        <div class="provider-limit-head">
          <span class="provider-limit-dot" aria-hidden="true"></span>
          <span class="provider-limit-name">${esc(p.name)}</span>
        </div>
        <div class="provider-limit-skeleton-line"></div>
        <div class="provider-limit-skeleton-line short"></div>
        <div class="provider-limit-skeleton-line"></div>
      </article>`).join('');
}

export function renderProviderLimitsSection(data, state = {}) {
  const providers = data && Array.isArray(data.providers) ? data.providers : [];
  const error = state && state.error ? String(state.error) : '';
  const updatedAt = data && Number(data.updated_at) > 0 ? Number(data.updated_at) * 1000 : 0;
  let body;
  if (!providers.length) {
    if (error) {
      body = `<div class="provider-limit-card provider-limit-error">
        <div class="provider-limit-status error">Could not load subscription limits — ${esc(error)}</div>
        <div class="stats-note">Use Refresh to try again.</div>
      </div>`;
    } else {
      body = `<div class="provider-limits-grid">${renderProviderLimitsSkeleton()}</div>`;
    }
  } else {
    body = `<div class="provider-limits-grid">${providers.map(renderProviderLimitCard).join('')}</div>`;
    if (error) body += `<div class="stats-note">Latest limits refresh failed: ${esc(error)}</div>`;
  }
  const updated = updatedAt
    ? `<span class="stats-limits-updated" title="${esc(new Date(updatedAt).toLocaleString())}">Updated ${esc(relTime(updatedAt))}</span>`
    : '';
  return `
    <section class="stats-limits-section" id="provider-limits-section" aria-label="Subscription usage limits">
      <div class="stats-limits-header">
        <div class="stats-limits-title-wrap">
          <span class="stat-section-title">Subscription limits</span>
          <span class="stats-limits-subtitle">5-hour, rolling, weekly, monthly and daily usage</span>
        </div>
        ${updated}
      </div>
      ${body}
    </section>`;
}

export function detectFsLanguage(path) {
  const name = (path || '').split('/').pop() || '';
  const lower = name.toLowerCase();
  if (lower === 'cmakelists.txt' || lower.endsWith('.cmake')) return 'cmake';
  if (lower === 'dockerfile' || lower.startsWith('dockerfile.')) return 'dockerfile';
  if (lower === 'makefile' || lower === 'gnumakefile') return 'makefile';
  const dot = lower.lastIndexOf('.');
  const ext = dot >= 0 ? lower.slice(dot + 1) : '';
  const map = {
    js: 'javascript', mjs: 'javascript', cjs: 'javascript', jsx: 'javascript',
    ts: 'typescript', tsx: 'typescript', mts: 'typescript', cts: 'typescript',
    py: 'python', pyw: 'python',
    c: 'c', h: 'c',
    cc: 'cpp', cpp: 'cpp', cxx: 'cpp', hpp: 'cpp', hh: 'cpp', hxx: 'cpp',
    rs: 'rust', go: 'go', java: 'java', kt: 'kotlin', kts: 'kotlin',
    rb: 'ruby', php: 'php', swift: 'swift',
    cs: 'csharp', fs: 'fsharp',
    sh: 'bash', bash: 'bash', zsh: 'bash', fish: 'bash',
    json: 'json', jsonc: 'json',
    yml: 'yaml', yaml: 'yaml',
    toml: 'ini', ini: 'ini', conf: 'ini', cfg: 'ini',
    md: 'markdown', markdown: 'markdown',
    html: 'xml', htm: 'xml', xhtml: 'xml', svg: 'xml', xml: 'xml',
    css: 'css', scss: 'scss', less: 'less',
    sql: 'sql', graphql: 'graphql', gql: 'graphql',
    diff: 'diff', patch: 'diff',
    r: 'r', lua: 'lua', pl: 'perl', pm: 'perl',
    vim: 'vim', proto: 'protobuf',
    txt: 'plaintext', log: 'plaintext',
  };
  return map[ext] || '';
}

export function parseToolValue(value) {
  if (typeof value !== 'string') return value || {};
  try {
    return JSON.parse(value);
  } catch (error) {
    return { raw: value };
  }
}

export function sessionIdFromTaskResult(result) {
  if (result == null) return '';
  let obj = result;
  if (typeof result === 'string') {
    try { obj = JSON.parse(result); } catch (e) {
      const m = result.match(/task_id:\s*(\S+)/);
      return (m && m[1].indexOf('bg_') !== 0) ? m[1] : '';
    }
  }
  if (typeof obj !== 'object') return '';
  if (obj.result && typeof obj.result === 'object') {
    const nested = sessionIdFromTaskResult(obj.result);
    if (nested) return nested;
  }
  const meta = obj.metadata || {};
  let sid = meta.sessionId || meta.task_id || obj.sessionId || obj.task_id || '';
  if (sid && String(sid).indexOf('bg_') !== 0) return String(sid);
  if (typeof obj.output === 'string') {
    const m = obj.output.match(/task_id:\s*(\S+)/);
    if (m && m[1].indexOf('bg_') !== 0) return m[1];
  }
  return '';
}

export function extractChildSessionId(tc) {
  if (!tc) return '';
  const toolName = (tc.tool_name || '').toLowerCase();
  if (toolName !== 'task' && toolName !== 'dispatch_agent') return '';
  let sid = sessionIdFromTaskResult(tc.result);
  if (sid) return sid;
  if (tc.arguments) {
    const args = parseToolValue(tc.arguments);
    if (args && typeof args === 'object') {
      const candidate = args.sessionId || args.task_id || '';
      if (candidate && String(candidate).startsWith('ses_')) {
        return String(candidate);
      }
    }
  }
  return '';
}

const TASK_ACTION_LABELS = { run: 'New', wait: 'Wait', status: 'Team status', kill: 'Stop', message: 'Message' };

// What a `task` call did, for its card: { action, kind, label, name, sid, model,
// status, background, prompt, output }. `names` maps known task ids to titles.
// A failed run is not a failed tool call, so status comes from the result.
export function describeTaskCall(tc, names) {
  const parsed = tc && tc.arguments ? parseToolValue(tc.arguments) : {};
  const args = parsed && typeof parsed === 'object' ? parsed : {};
  let result = tc && tc.result != null ? parseToolValue(tc.result) : {};
  if (!result || typeof result !== 'object') result = { output: String(result) };
  const meta = result.metadata && typeof result.metadata === 'object' ? result.metadata : {};
  const action = args.action || 'run';
  const notStarted = meta.status === 'not_started';
  const resumed = action === 'run' && (!!args.task_id || meta.resumed === true);
  const kind = notStarted ? 'reuse' : resumed ? 'continued' : action === 'run' ? 'new' : action;
  const label = notStarted ? 'Reuse check' : resumed ? 'Continued' : TASK_ACTION_LABELS[action] || action;
  const sid = notStarted ? '' : extractChildSessionId(tc);
  const target = args.task_id === 'lead' ? 'Orchestrator' : '';
  const firstLine = String(args.prompt || '').trim().split('\n')[0];
  const fallback = action === 'run' ? firstLine || 'Subagent'
    : action === 'wait' ? 'Waiting for reports'
    : action === 'status' ? 'All subagents' : 'Subagent';
  const name = meta.description || (names && names.get(sid || args.task_id)) || args.description || target || fallback;
  let status = '';
  if (tc && tc.status === 'running') status = 'running';
  else if ((tc && tc.status === 'error') || result.error) status = 'error';
  else if (notStarted) status = 'not_started';
  else if (action === 'run') status = meta.status || 'done';
  const output = result.output || result.error || result.raw || '';
  return {
    action, kind, label, name, sid, status,
    model: meta.model || args.model || '',
    background: meta.background === true || args.background === true,
    prompt: String(args.prompt || ''),
    output: typeof output === 'string' ? output : JSON.stringify(output, null, 2),
  };
}

export function esc(s) {
  const str = String(s == null ? '' : s);
  return str.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;').replace(/'/g, '&#39;');
}

export function capitalize(s) { return s.charAt(0).toUpperCase() + s.slice(1); }

export function relTime(ts) {
  const d = Date.now() - ts;
  if (d < 60e3) return 'just now';
  if (d < 3600e3) return Math.floor(d/60e3) + 'm ago';
  if (d < 86400e3) return Math.floor(d/3600e3) + 'h ago';
  return new Date(ts).toLocaleDateString();
}

export function extractFrontmatter(src) {
  if (typeof src !== 'string') return { frontmatter: null, body: src || '' };
  const trimmed = src.replace(/^[\uFEFF\r\n\s]+/, '');
  if (!trimmed.startsWith('---')) {
    return { frontmatter: null, body: src };
  }

  // Opening fence: require the `---` line to end OR be followed by a
  // YAML-ish `key:`/`key :` line — avoids treating a horizontal rule or an
  // arbitrary separator as frontmatter.
  const fenceEnd = trimmed.indexOf('\n');
  const openLine = fenceEnd >= 0 ? trimmed.slice(0, fenceEnd) : trimmed;
  if (!/^---[ \t]*$/.test(openLine)) {
    return { frontmatter: null, body: src };
  }
  const tail = fenceEnd >= 0 ? trimmed.slice(fenceEnd + 1) : '';
  const keyLine = /^([ \t]*[A-Za-z0-9_][\w.-]*[ \t]*:[ \t]*(?:[^\n]*|$))/.exec(tail);
  const closeOnly = /^([ \t]*---[ \t]*|\r?\n[ \t]*\.\.\.[ \t]*)/.exec(tail);
  // Plain closing fence with no keys is still valid YAML (empty map).
  if (!keyLine && !closeOnly) {
    return { frontmatter: null, body: src };
  }

  const contentStart = fenceEnd + 1;
  const closeRegex = /\r?\n(---|...)[ \t]*(?=\r?\n|$)/g;
  closeRegex.lastIndex = contentStart;
  const matchClose = closeRegex.exec(trimmed);
  if (!matchClose) return { frontmatter: null, body: src };

  const frontmatter = trimmed.slice(contentStart, matchClose.index);
  const bodyStart = matchClose.index + matchClose[0].length;
  let body = trimmed.slice(bodyStart);
  if (body.startsWith('\n')) body = body.slice(1);
  else if (body.startsWith('\r\n')) body = body.slice(2);

  return { frontmatter, body };
}

export function stripFrontmatter(text) {
  return extractFrontmatter(text);
}

export function transformWikilinks(src) {
  if (typeof src !== 'string') return src;
  const lines = src.split('\n');
  let inFence = false;
  const out = [];

  const pattern = /(!?)\[\[\s*([^\]|#]*?)\s*(?:#([^\]|]+))?\s*(?:\|([^\]]+))?\s*\]\]/g;

  for (const line of lines) {
    if (/^\s*```/.test(line)) { inFence = !inFence; out.push(line); continue; }
    if (inFence) { out.push(line); continue; }

    const parts = line.split(/(`[^`]+`)/);
    for (let i = 0; i < parts.length; i++) {
      if (!parts[i].startsWith('`')) {
        parts[i] = parts[i].replace(pattern, (_, isEmbedStr, targetRaw, headingRaw, aliasRaw) => {
          const isEmbed = Boolean(isEmbedStr);
          const target = (targetRaw || '').trim();
          const heading = (headingRaw || '').trim();
          const alias = (aliasRaw || '').trim();
          const hasExt = /\.[a-zA-Z0-9]+$/.test(target);

          let headingSlug = '';
          if (heading) {
            headingSlug = '#' + heading.toLowerCase().trim().replace(/[^\w\s-]/g, '').replace(/\s+/g, '-');
          }

          if (isEmbed) {
            if (hasExt && /\.(png|jpg|jpeg|gif|svg|webp)$/i.test(target)) {
              const alt = alias || target;
              return '![' + alt + '](<' + target + '>)';
            } else {
              const display = alias || (target + (heading ? ' > ' + heading : ''));
              const noteTarget = target ? (target + (target && !hasExt ? '.md' : '') + headingSlug) : headingSlug;
              return '<div class="md-transclusion-card" data-href="' + esc(noteTarget) + '">📄 <strong>' + esc(display) + '</strong></div>';
            }
          }

          if (!target && heading) {
            const disp = alias || ('#' + heading);
            return '[' + disp + '](<' + headingSlug + '>)';
          }

          const noteTarget = target + (target && !hasExt ? '.md' : '') + headingSlug;
          const disp = alias || (target + (heading ? ' > ' + heading : ''));
          return '[' + disp + '](<' + noteTarget + '>)';
        });
      }
    }
    out.push(parts.join(''));
  }
  return out.join('\n');
}

// Command catalog data (pure). Handlers stay in app.js.

export const SLASH_COMMANDS = [
  { name: '/help',        desc: 'Show help and keyboard shortcuts' },
  { name: '/model',       desc: 'Select a model from any provider' },
  { name: '/agent',       desc: 'Select agent mode: Orchestrator, Autonomous Monitor, Plan' },
  { name: '/variant',     desc: 'Select thinking / reasoning effort' },
  { name: '/theme',       desc: 'Select a UI theme color' },
  { name: '/new',         desc: 'Start a new session' },
  { name: '/rename',      desc: 'Edit session name and workspace' },
  { name: '/prompt',      desc: 'Show the system prompt' },
  { name: '/session',     desc: 'Manage and load saved sessions' },
  { name: '/compact',     desc: 'Summarize conversation to save context' },
  { name: '/queue',       desc: 'List or drop queued prompts (/queue rm <n>)' },
  { name: '/clear-queue', desc: 'Clear all queued prompts' },
  { name: '/retry',       desc: 'Resend the last user prompt' },
  { name: '/tools',       desc: 'Toggle tool use: on|off' },
];

export const PALETTE_COMMANDS = [
  { id: 'session_new',         label: 'New Session',              sublabel: 'Ctrl+N',        category: 'Session' },
  { id: 'session_list',        label: 'Switch Session',           sublabel: '/session',      category: 'Session' },
  { id: 'session_rename',      label: 'Edit Session',             sublabel: '/rename',       category: 'Session' },
  { id: 'session_compact',     label: 'Compact Context',          sublabel: '/compact',      category: 'Session' },
  { id: 'session_clear_queue', label: 'Clear Prompt Queue',       sublabel: '/clear-queue',  category: 'Session' },
  { id: 'session_retry',       label: 'Retry Last Prompt',        sublabel: '/retry',        category: 'Session' },
  { id: 'agent_mode',          label: 'Agent Mode',               sublabel: '/agent',        category: 'Agent' },
  { id: 'model_select',        label: 'Select Model',             sublabel: '/model',        category: 'Model' },
  { id: 'model_variant',       label: 'Select Reasoning Variant', sublabel: '/variant',      category: 'Model' },
  { id: 'thinking_toggle',     label: 'Toggle Thinking Trace',    sublabel: 'F2',            category: 'View' },
  { id: 'chat_open',           label: 'Chat',                    sublabel: 'Alt+1',         category: 'View' },
  { id: 'files_open',          label: 'Changed Files',            sublabel: 'Alt+2',         category: 'View' },
  { id: 'stats_open',          label: 'Session Stats',            sublabel: 'Alt+3',         category: 'View' },
  { id: 'prompt_view',         label: 'View system prompt',       sublabel: '/prompt',       category: 'View' },
  { id: 'sessions_open',       label: 'Sessions & Subagents',     sublabel: 'Alt+4',         category: 'View' },
  { id: 'terminal_open',       label: 'Terminal',                 sublabel: 'Alt+5',         category: 'View' },
  { id: 'theme_select',        label: 'Switch Theme',             sublabel: '/theme',        category: 'Appearance' },
  { id: 'help',                label: 'Help & Shortcuts',         sublabel: '/help',         category: 'General' },
];

// Streaming markdown is rendered as append-only "stable" chunks plus a small
// live tail, so each token re-parses only the paragraph being written instead
// of the whole reply (and selections in finished paragraphs survive).
// Returns the largest offset >= `from` where `text` can be split into two
// independently renderable markdown documents: just after a blank line that
// is outside any code fence or $$ math block and is followed by an unindented
// line (an indented one may continue a list item). `from` must itself be a
// safe split point (0 or a value this function returned). Rare constructs
// that still render differently when split (reference links, HTML blocks)
// are corrected by the full render when the stream ends.
export function findStableMarkdownCut(text, from = 0) {
  let pos = from;
  if (from === 0 && /^---\r?\n/.test(text)) {
    const end = text.search(/\n---[ \t]*(\r?\n|$)/);
    if (end < 0) return 0;
    const nl = text.indexOf('\n', end + 1);
    if (nl < 0) return 0;
    pos = nl + 1;
  }
  let cut = from;
  let fence = '';
  let inMath = false;
  let prevBlank = false;
  while (pos < text.length) {
    const nl = text.indexOf('\n', pos);
    if (nl < 0) break;  // the last line is still being written
    const line = text.slice(pos, nl);
    if (prevBlank && !fence && !inMath && line.length > 0 && !/^\s/.test(line)) cut = pos;
    const m = /^ {0,3}(`{3,}|~{3,})/.exec(line);
    if (m) {
      if (!fence) fence = m[1];
      else if (m[1][0] === fence[0] && m[1].length >= fence.length && line.trim() === m[1]) fence = '';
    } else if (!fence) {
      const dollars = line.split('$$').length - 1;
      if (dollars % 2 === 1) inMath = !inMath;
    }
    prevBlank = line.trim() === '';
    pos = nl + 1;
  }
  return cut;
}

// Delay before the next /api/health probe while the server is unreachable:
// 2 s, 4 s, 8 s, then 10 s.
export function healthRetryDelayMs(failures) {
  return Math.min(2000 * Math.pow(2, Math.max(0, failures - 1)), 10000);
}

// Per-request timeout for a session load. Early attempts fail fast on a dead
// socket; later ones allow for a slow but working load (a long history).
export function sessionLoadAttemptTimeoutMs(attempt) {
  if (attempt <= 1) return 8000;
  if (attempt === 2) return 15000;
  return 30000;
}

// Runs attempt(n) until it returns a truthy value. Waits healthRetryDelayMs
// between attempts and gives up with an Error once the next wait would pass
// the budget. now() and sleep(ms) are injectable.
export async function retryWithBudget(attempt, budgetMs, opts = {}) {
  const now = opts.now || (() => Date.now());
  const sleep = opts.sleep || ((ms) => new Promise((resolve) => setTimeout(resolve, ms)));
  const deadline = now() + budgetMs;
  for (let n = 1; ; n++) {
    const value = await attempt(n);
    if (value) return value;
    const delay = healthRetryDelayMs(n);
    if (now() + delay > deadline) throw new Error('retry budget exhausted');
    await sleep(delay);
  }
}

// Proxies answer 502-504 while the server restarts; those are retried.
export function isRetryableHttpStatus(status) {
  return status === 502 || status === 503 || status === 504;
}

// A reply cut off by a server restart is shown with its partial text, but
// the server never persisted that partial. A history refresh (after the
// retry finishes) would drop it silently, so keep each such partial in the
// position it had: right after the fresh copy of the prompt that started it.
// The turn that failed last is handled by keepFailedTurn.
export function keepInterruptedPartials(local, fresh) {
  const persisted = new Set(fresh.filter(m => m.role === 'assistant').map(m => m.content || ''));
  for (let i = 0; i < local.length - 1; i++) {
    const m = local[i];
    if (m.role !== 'assistant' || !m.streamError || !m.content || persisted.has(m.content)) continue;
    let prompt = null;
    for (let j = i - 1; j >= 0; j--) { if (local[j].role === 'user') { prompt = local[j]; break; } }
    const at = prompt ? fresh.findIndex(x => x.role === 'user' && x.content === prompt.content) : -1;
    if (at < 0) { fresh.push(m); continue; }
    let k = at + 1;
    while (k < fresh.length && fresh[k].role !== 'user') k++;
    fresh.splice(k, 0, m);
  }
}


// Session switching cache helpers: determine whether a session has cached messages
// ready for instant rendering (0ms latency) or needs to display a loading state.
export function isSessionSwitchCached(session) {
  return !!(session && session.messages && session.messages.length > 0);
}

export function shouldShowSessionLoading(session) {
  if (!session) return false;
  if (isSessionSwitchCached(session)) return false;
  return !!(session.stub || !session.messages || (session.message_count && session.message_count > 0));
}

// T24: "Folder not found" block shared by the Explorer and Changes tabs so a
// moved or deleted workspace reads the same in both.
export function folderMissingHtml(wsDisplay) {
  const shown = wsDisplay || 'workspace';
  return `
          <div class="files-empty fs-workspace-missing">
            <div class="files-empty-title" style="font-weight:600;margin-bottom:6px;">Folder not found</div>
            <div class="files-empty-desc" style="font-size:var(--text-sm);color:var(--muted);line-height:1.4;">The directory <code style="font-family:var(--font-mono);background:var(--surface);padding:2px 6px;border-radius:4px;">${escHtmlForFs(shown)}</code> does not exist on disk.</div>
          </div>`;
}

// T24: accessible label + state for the file-tree collapse button.
export function fsTreeToggleState(collapsed) {
  return {
    title: collapsed ? 'Show file tree (Alt+F)' : 'Hide file tree (Alt+F)',
    ariaLabel: collapsed ? 'Show file tree' : 'Hide file tree',
    ariaExpanded: collapsed ? 'false' : 'true',
    collapsed: collapsed ? 'true' : 'false',
  };
}

function escHtmlForFs(v) {
  return String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}

// T25: bound the in-memory message history of open sessions. Returns the ids
// whose loaded messages should be dropped (they reload on next switch). The
// active session and sessions with a live stream/generation are never chosen.
export function selectSessionsToEvict(sessions, activeId, maxLoaded) {
  const list = Array.isArray(sessions) ? sessions : [];
  const loaded = list.filter(s => s && s.loaded);
  const excess = loaded.length - Math.max(1, maxLoaded | 0);
  if (excess <= 0) return [];
  const candidates = loaded
    .filter(s => s.id !== activeId && !s.busy)
    .sort((a, b) => (a.lastActiveAt || 0) - (b.lastActiveAt || 0));
  return candidates.slice(0, excess).map(s => s.id);
}


// ── Composer attachments (pure; see todo/file-image-uploads.md) ──────────────
// Images are sent inline as generate `attachments`; every other file is
// uploaded to the session and referenced by path in the message text.
const IMAGE_MIME_TYPES = ['image/png', 'image/jpeg', 'image/webp', 'image/gif'];
const IMAGE_MAX_BYTES = 10 * 1024 * 1024;
const FILE_MAX_BYTES = 25 * 1024 * 1024;
export const MAX_ATTACHMENTS_PER_MESSAGE = 10;

// 'image' only for the four inline-safe raster types (svg is a file).
export function classifyAttachment(file) {
  const type = String((file && file.type) || '').toLowerCase();
  return IMAGE_MIME_TYPES.includes(type) ? 'image' : 'file';
}

// Error text when a file is over its kind's size cap, else ''.
export function attachmentSizeError(kind, size, name) {
  const max = kind === 'image' ? IMAGE_MAX_BYTES : FILE_MAX_BYTES;
  if (Number(size) <= max) return '';
  const label = kind === 'image' ? 'Image' : 'File';
  return label + ' "' + String(name || 'file') + '" is too large (max ' + formatBytes(max) + ')';
}

// Error text when a message already holds the maximum number of attachments.
export function attachmentCountError(count) {
  if (count < MAX_ATTACHMENTS_PER_MESSAGE) return '';
  return 'At most ' + MAX_ATTACHMENTS_PER_MESSAGE + ' attachments per message';
}

// The base64 payload of a FileReader data URL ("data:<mime>;base64,<data>").
export function stripDataUrlPrefix(dataUrl) {
  const s = String(dataUrl || '');
  const comma = s.indexOf(',');
  return comma < 0 ? '' : s.slice(comma + 1);
}

// Lines that reference uploaded files in the user text. `files` items are
// {path, mime_type, size}; entries without a path are skipped.
function buildFileReferenceLines(files) {
  const lines = [];
  for (const f of Array.isArray(files) ? files : []) {
    if (!f || !f.path) continue;
    const mime = f.mime_type || 'application/octet-stream';
    const size = Number(f.size) >= 0 ? formatBytes(Number(f.size)) : '';
    lines.push('Attached file: ' + f.path + ' (' + mime + (size ? ', ' + size : '') + ')');
  }
  return lines;
}

// A reloaded image larger than this (base64 chars, ~3 MB decoded) is shown as
// a chip instead of a thumbnail: data URLs of that size in the DOM and in the
// session cache cost more than the preview is worth.
const HISTORY_PREVIEW_MAX_B64 = 4 * 1024 * 1024;

// Attachment meta for a stored image envelope, in the shape
// renderMessageAttachments() expects ({kind, name, previewUrl, ...}).
export function historyAttachmentMeta(images) {
  const out = [];
  for (const im of Array.isArray(images) ? images : []) {
    if (!im || typeof im.data !== 'string' || typeof im.mime_type !== 'string') continue;
    const meta = { kind: 'image', name: im.description || 'image', mime_type: im.mime_type };
    if (im.data.length <= HISTORY_PREVIEW_MAX_B64) {
      meta.previewUrl = 'data:' + im.mime_type + ';base64,' + im.data;
    }
    out.push(meta);
  }
  return out;
}

// User text followed by the file reference lines, separated by a blank line.
export function appendFileReferences(text, files) {
  const body = String(text == null ? '' : text);
  const lines = buildFileReferenceLines(files);
  if (!lines.length) return body;
  return body ? body + '\n\n' + lines.join('\n') : lines.join('\n');
}

// A stored user row: plain text, or the image envelope {"text","images":[{mime_type,data,description}]}.
// Anything that is not that envelope (including malformed JSON) is returned as text. Never throws.
export function parseUserContent(raw) {
  if (typeof raw !== 'string') return { text: '', images: [] };
  const plain = { text: raw, images: [] };
  // Cheap guard: only JSON-looking rows that mention "images" are parsed.
  if (!raw.trimStart().startsWith('{') || raw.indexOf('"images"') < 0) return plain;
  let env;
  try { env = JSON.parse(raw); } catch (_) { return plain; }
  if (!env || typeof env !== 'object' || typeof env.text !== 'string' || !Array.isArray(env.images)) return plain;
  const images = [];
  for (const im of env.images) {
    if (!im || typeof im !== 'object') continue;
    if (typeof im.data !== 'string' || typeof im.mime_type !== 'string') continue;
    if (im.mime_type.toLowerCase().indexOf('image/') !== 0) continue;
    images.push({
      mime_type: im.mime_type,
      data: im.data,
      description: typeof im.description === 'string' ? im.description : ''
    });
  }
  return { text: env.text, images };
}

// T34.1: image prompts queued client-side while a turn runs. True when the
// head of session.imageQueue may be sent now: the session is still open and
// idle (no live stream, not generating, no dispatch already in flight).
export function shouldDispatchImageQueue(session, openSessions) {
  if (!session || !Array.isArray(session.imageQueue) || session.imageQueue.length === 0) return false;
  if (!Array.isArray(openSessions) || openSessions.indexOf(session) < 0) return false;
  return !session.generating && !session.stream && !session.dispatchingImage;
}

// T36.1: the generating flag a session should show after GET /session/:id.
// A live stream is authoritative; otherwise the server decides, except for the
// turn the user just stopped, which is winding down and must not show running.
export function reconcileGenerating(session, info) {
  if (session && session.stream) return true;
  if (!info || !info.generating) return false;
  if (session && session.stoppedTurn != null && info.turn === session.stoppedTurn) return false;
  return true;
}

// Keep only queued prompts the server still holds (`queued_prompts` from GET
// /session/:id or the resume snapshot) or that are still being POSTed, so a
// missed backend.user.message.injected cannot leave a stale "N in queue".
// Preserves client order; duplicates are kept only as many times as the server
// (or an in-flight request) accounts for them. `inFlight` is a Map of
// text -> pending POST count, a Set, or an array of texts.
export function reconcilePromptQueue(clientQueue, serverQueued, inFlight) {
  const client = Array.isArray(clientQueue) ? clientQueue : [];
  const server = Array.isArray(serverQueued) ? serverQueued : [];
  const bump = (map, key, n) => map.set(key, (map.get(key) || 0) + n);
  const counts = new Map();
  for (const text of server) bump(counts, String(text), 1);
  const flight = new Map();
  if (inFlight instanceof Map) {
    for (const [text, n] of inFlight) bump(flight, String(text), Number(n) || 0);
  } else if (inFlight instanceof Set || Array.isArray(inFlight)) {
    for (const text of inFlight) bump(flight, String(text), 1);
  }
  const kept = [];
  for (const item of client) {
    const text = typeof item === 'string'
      ? item
      : (item && typeof item.text === 'string' ? item.text : '');
    const left = counts.get(text) || 0;
    if (left > 0) {
      counts.set(text, left - 1);
      kept.push(text);
      continue;
    }
    const pending = flight.get(text) || 0;
    if (pending > 0) {
      flight.set(text, pending - 1);
      kept.push(text);
    }
  }
  return kept;
}

// T36.5: a model switch is remembered per session in local storage until the
// server stores it (the server persists provider/model only on the next
// generate). `storage` is localStorage.
const SESSION_MODEL_KEY_PREFIX = 'qcode-session-model:';
const SESSION_MODEL_TTL_MS = 30 * 24 * 60 * 60 * 1000;

function sessionModelKey(sessionId) {
  return SESSION_MODEL_KEY_PREFIX + sessionId;
}

export function rememberSessionModel(storage, sessionId, provider, model, now = Date.now()) {
  if (!storage || !sessionId || !model) return false;
  try {
    storage.setItem(sessionModelKey(sessionId), JSON.stringify({
      provider: provider || '',
      model: String(model),
      at: now
    }));
    return true;
  } catch (_) {
    return false;
  }
}

export function forgetSessionModel(storage, sessionId) {
  if (!storage || !sessionId) return;
  try { storage.removeItem(sessionModelKey(sessionId)); } catch (_) {}
}

// Returns the provider/model the session should show: the remembered switch
// when one exists, otherwise the server-stored pair. An override is dropped
// once the server reports the same pair (it caught up), and when it is
// malformed or older than 30 days.
export function resolveSessionModel(storage, sessionId, serverProvider, serverModel, now = Date.now()) {
  const server = { provider: serverProvider || '', model: serverModel || '' };
  if (!storage || !sessionId) return server;
  let raw = null;
  try { raw = storage.getItem(sessionModelKey(sessionId)); } catch (_) { return server; }
  if (raw == null) return server;
  let rec = null;
  try { rec = JSON.parse(raw); } catch (_) { rec = null; }
  const at = rec && typeof rec === 'object' ? Number(rec.at) : NaN;
  const valid = rec && typeof rec === 'object' && typeof rec.model === 'string' && rec.model
    && Number.isFinite(at) && at > 0 && now - at <= SESSION_MODEL_TTL_MS;
  if (!valid) {
    forgetSessionModel(storage, sessionId);
    return server;
  }
  const override = { provider: typeof rec.provider === 'string' ? rec.provider : '', model: rec.model };
  if (override.provider === server.provider && override.model === server.model) {
    forgetSessionModel(storage, sessionId);
    return server;
  }
  return override;
}

// Body for POST /rename from the Edit Session form: only the fields that
// changed (trimmed). Returns null when nothing changed, or { error } when the
// form cannot be saved. Workspace paths must be absolute or start with ~.
export function editSessionPayload(sessionId, current, next) {
  const cur = current || {};
  const nxt = next || {};
  const title = String(nxt.title == null ? '' : nxt.title).trim();
  const workspace = String(nxt.workspace == null ? '' : nxt.workspace).trim();
  const curTitle = String(cur.title || '').trim();
  const curWs = String(cur.workspace || '').trim().replace(/\/+$/, '') || (cur.workspace ? '/' : '');
  if (!title) return { error: 'Enter a session name' };
  const body = { session_id: sessionId };
  if (title !== curTitle) body.title = title;
  if (workspace) {
    if (!workspace.startsWith('/') && !workspace.startsWith('~')) {
      return { error: 'Workspace must be a full path starting with / or ~' };
    }
    const normWs = workspace.length > 1 ? workspace.replace(/\/+$/, '') : workspace;
    if (normWs !== curWs) body.workspace = normWs;
  }
  return (body.title || body.workspace) ? body : null;
}

// Compact summary of GET /session/{id}/system-prompt for the viewer meta line.
// `chars` counts the system prompt only; the per-turn reminder
// is reported separately via hasTurnPrefix.
export function summarizeSystemPrompt(data) {
  const d = data || {};
  const prompt = typeof d.system_prompt === 'string' ? d.system_prompt : '';
  const turnPrefix = typeof d.turn_prefix === 'string' ? d.turn_prefix : '';
  const serverTokens = d.approx_tokens_total !== null && d.approx_tokens_total !== undefined
    ? Number(d.approx_tokens_total)
    : NaN;
  const approxTokens = Number.isFinite(serverTokens) && serverTokens >= 0
    ? serverTokens
    : Math.round(prompt.length / 4);
  return {
    chars: prompt.length,
    approxTokens,
    instructionCount: Array.isArray(d.instructions) ? d.instructions.length : 0,
    hasTurnPrefix: turnPrefix.length > 0,
  };
}

// Queued prompts in the chat: one pending user bubble per prompt, a head row
// with the count, and "Clear all" only when there is more than one. `queue`
// holds strings or { text, images } (image prompts). Each remove button carries
// the item's index (data-queue-index) so the handler can find it.
const QUEUED_CLOCK_SVG = '<svg class="ui-icon" width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><circle cx="12" cy="12" r="9"/><polyline points="12 7 12 12 15 14"/></svg>';
const QUEUED_X_SVG = '<svg class="ui-icon" width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5" stroke-linecap="round" aria-hidden="true"><line x1="6" y1="6" x2="18" y2="18"/><line x1="18" y1="6" x2="6" y2="18"/></svg>';
export function queuedBlockHtml(queue) {
  const items = Array.isArray(queue) ? queue : [];
  const n = items.length;
  const head = '<div class="queued-head">'
    + '<span class="queued-label">' + QUEUED_CLOCK_SVG + '<span>Queued · ' + n + '</span></span>'
    + '<span class="queued-when">sent at the next step</span>'
    + (n > 1 ? '<button type="button" class="queued-clear-all" data-queue-clear>Clear all</button>' : '')
    + '</div>';
  const rows = items.map((item, i) => {
    const text = typeof item === 'string' ? item : ((item && item.text) || '');
    const images = typeof item === 'string' ? 0 : Number((item && item.images) || 0);
    const chip = images
      ? '<span class="queued-chip">📎 ' + images + ' image' + (images > 1 ? 's' : '') + '</span>'
      : '';
    const body = text ? '<div class="queued-text">' + esc(text) + '</div>' : '';
    return '<div class="queued-row"><div class="queued-bubble">' + chip + body
      + '<button type="button" class="queued-remove" data-queue-index="' + i + '"'
      + ' aria-label="Remove queued prompt" title="Remove queued prompt">' + QUEUED_X_SVG + '</button>'
      + '</div></div>';
  }).join('');
  return head + rows;
}

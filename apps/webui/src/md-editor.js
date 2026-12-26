// Live markdown editor for the Files tab, in the style of Obsidian: the source is
// shown with the preview's typography, and markup characters stay hidden except
// where the cursor is. Needs window.CM (vendor-codemirror.min.js).

const HEADING = /^(?:ATX|Setext)Heading([1-6])$/;
const INLINE_CLASS = { StrongEmphasis: 'mdl-strong', Emphasis: 'mdl-em', Strikethrough: 'mdl-strike', InlineCode: 'mdl-code', Link: 'mdl-link', Autolink: 'mdl-link', URL: 'mdl-url', Image: 'mdl-image' };

// Length of the YAML frontmatter block at the top of the document (0 if none).
function frontmatterEnd(doc) {
  if (doc.lines < 2 || doc.line(1).text.trimEnd() !== '---') return 0;
  for (let n = 2; n <= Math.min(doc.lines, 200); n++) {
    if (doc.line(n).text.trimEnd() === '---') return doc.line(n).to;
  }
  return 0;
}

function livePreview(CM) {
  const { Decoration, WidgetType, ViewPlugin, syntaxTree } = CM;

  class Bullet extends WidgetType {
    eq() { return true; }
    toDOM() {
      const el = document.createElement('span');
      el.className = 'mdl-marker mdl-bullet';
      el.textContent = '•';
      return el;
    }
  }
  class Rule extends WidgetType {
    eq() { return true; }
    toDOM() {
      const el = document.createElement('span');
      el.className = 'mdl-rule';
      return el;
    }
  }
  class Checkbox extends WidgetType {
    constructor(checked) { super(); this.checked = checked; }
    eq(other) { return other.checked === this.checked; }
    ignoreEvent() { return true; }
    toDOM(view) {
      const wrap = document.createElement('span');
      wrap.className = 'mdl-marker';
      const box = document.createElement('input');
      box.type = 'checkbox';
      box.checked = this.checked;
      box.setAttribute('aria-label', 'Task done');
      box.addEventListener('mousedown', (e) => e.preventDefault());
      box.addEventListener('click', (e) => {
        e.preventDefault();
        const line = view.state.doc.lineAt(view.posAtDOM(wrap));
        const m = /^(\s*(?:[-*+]|\d+[.)])\s+\[)([ xX])\]/.exec(line.text);
        if (!m) return;
        const at = line.from + m[1].length;
        view.dispatch({ changes: { from: at, to: at + 1, insert: m[2] === ' ' ? 'x' : ' ' } });
      });
      wrap.appendChild(box);
      return wrap;
    }
  }

  const hide = Decoration.replace({});
  const mark = (cls) => Decoration.mark({ class: cls });
  const lineClass = (cls) => Decoration.line({ class: cls });

  function build(view) {
    const { state } = view;
    const { doc } = state;
    const out = [];
    const ranges = view.hasFocus ? state.selection.ranges : [];
    const touches = (from, to) => ranges.some((r) => r.from <= to && r.to >= from);
    const lineActive = (pos) => { const l = doc.lineAt(pos); return touches(l.from, l.to); };
    const add = (from, to, deco) => { if (to > from) out.push(deco.range(from, to)); };
    const eachLine = (from, to, vis, fn) => {
      let line = doc.lineAt(Math.max(from, vis.from));
      const end = Math.min(to, vis.to);
      for (;;) {
        fn(line);
        if (line.to >= end || line.number === doc.lines) break;
        line = doc.line(line.number + 1);
      }
    };
    const fmEnd = frontmatterEnd(doc);

    for (const vis of view.visibleRanges) {
      if (fmEnd > vis.from) eachLine(0, fmEnd, vis, (l) => out.push(lineClass('mdl-frontmatter').range(l.from)));
      syntaxTree(state).iterate({
        from: vis.from,
        to: vis.to,
        enter(node) {
          const { name, from, to } = node;
          if (name === 'Document') return undefined;
          if (from < fmEnd) return to > fmEnd ? undefined : false;

          const h = HEADING.exec(name);
          if (h) { eachLine(from, to, vis, (l) => out.push(lineClass('mdl-h mdl-h' + h[1]).range(l.from))); return undefined; }
          if (INLINE_CLASS[name]) add(from, to, mark(INLINE_CLASS[name]));

          switch (name) {
            case 'HeaderMark': {
              if (lineActive(from) || !/^ATX/.test(node.node.parent.name)) { add(from, to, mark('mdl-mark')); break; }
              // Hide the space next to the #s too, so the title starts at the margin.
              const line = doc.lineAt(from);
              let a = from, b = to;
              if (!line.text.slice(0, from - line.from).trim()) while (b < line.to && doc.sliceString(b, b + 1) === ' ') b++;
              else while (a > line.from && doc.sliceString(a - 1, a) === ' ') a--;
              add(a, b, hide);
              break;
            }
            case 'EmphasisMark': case 'StrikethroughMark': case 'CodeMark': {
              const p = node.node.parent;
              const inline = p.name !== 'FencedCode';
              add(from, to, inline && !touches(p.from, p.to) ? hide : mark('mdl-mark'));
              break;
            }
            case 'Link': {
              // Only [text](url) collapses; [ref] and [[wiki]] keep their brackets.
              const url = node.node.getChild('URL');
              const marks = node.node.getChildren('LinkMark');
              if (!url || marks.length < 3 || touches(from, to)) break;
              if (doc.lineAt(marks[1].from).to < to) break;
              add(marks[0].from, marks[0].to, hide);
              add(marks[1].from, to, hide);
              break;
            }
            case 'LinkMark': add(from, to, mark('mdl-mark')); break;
            case 'Blockquote': eachLine(from, to, vis, (l) => out.push(lineClass('mdl-quote').range(l.from))); break;
            case 'QuoteMark': {
              const b = doc.sliceString(to, to + 1) === ' ' ? to + 1 : to;
              add(from, b, lineActive(from) ? mark('mdl-mark') : hide);
              break;
            }
            case 'FencedCode': case 'CodeBlock':
              eachLine(from, to, vis, (l) => {
                const edge = (l.from <= from ? ' mdl-pre-first' : '') + (l.to >= to ? ' mdl-pre-last' : '');
                out.push(lineClass('mdl-pre' + edge).range(l.from));
              });
              break;
            case 'Table': eachLine(from, to, vis, (l) => out.push(lineClass('mdl-table').range(l.from))); break;
            case 'HTMLBlock': eachLine(from, to, vis, (l) => out.push(lineClass('mdl-html').range(l.from))); break;
            case 'HorizontalRule':
              add(from, to, lineActive(from) ? mark('mdl-mark') : Decoration.replace({ widget: new Rule() }));
              break;
            case 'ListMark': {
              const line = doc.lineAt(from);
              const lead = line.text.slice(0, from - line.from);
              if (lead.trim()) break; // list inside a quote, or "- - x"
              let depth = 0;
              for (let p = node.node.parent; p; p = p.parent) if (p.name === 'ListItem') depth++;
              out.push(Decoration.line({ class: 'mdl-li', attributes: { style: '--mdl-depth:' + depth } }).range(line.from));
              add(line.from, from, Decoration.mark({ class: 'mdl-indent', attributes: { style: 'width:' + (depth - 1) * 1.5 + 'em' } }));
              const rest = line.text.slice(to - line.from);
              const gap = /^\s/.test(rest) ? 1 : 0;
              const task = /^\s+\[([ xX])\]\s/.exec(rest);
              if (task && !lineActive(from)) add(from, to + task[0].length, Decoration.replace({ widget: new Checkbox(task[1] !== ' ') }));
              else if (!lineActive(from) && !/\d/.test(doc.sliceString(from, to))) add(from, to + gap, Decoration.replace({ widget: new Bullet() }));
              else add(from, to + gap, mark('mdl-marker'));
              break;
            }
          }
          return undefined;
        }
      });
    }
    return Decoration.set(out, true);
  }

  return ViewPlugin.fromClass(class {
    constructor(view) { this.decorations = build(view); }
    update(u) {
      if (u.docChanged || u.viewportChanged || u.selectionSet || u.focusChanged || syntaxTree(u.startState) !== syntaxTree(u.state)) {
        this.decorations = build(u.view);
      }
    }
  }, { decorations: (p) => p.decorations });
}

/**
 * Create the editor inside `parent`. `onChange(text)` runs after every user edit.
 */
export function createMarkdownEditor(CM, parent, onChange) {
  const { EditorState, EditorView, keymap } = CM;
  let loading = false;
  const insertTab = (view) => {
    const { main } = view.state.selection;
    const line = view.state.doc.lineAt(main.head);
    if (!main.empty || /^\s*(?:[-*+]|\d+[.)])\s/.test(line.text)) return CM.indentMore(view);
    view.dispatch(view.state.replaceSelection('  '));
    return true;
  };
  const extensions = [
    CM.history(),
    CM.search({ top: true }),
    keymap.of([{ key: 'Tab', run: insertTab, shift: CM.indentLess }]),
    CM.markdown({ base: CM.markdownLanguage }),
    keymap.of([...CM.searchKeymap, ...CM.historyKeymap, ...CM.defaultKeymap]),
    EditorView.lineWrapping,
    EditorView.contentAttributes.of({ 'aria-label': 'Markdown editor', spellcheck: 'false' }),
    livePreview(CM),
    EditorView.updateListener.of((u) => { if (u.docChanged && !loading) onChange(u.state.doc.toString()); })
  ];
  const newState = (text) => EditorState.create({ doc: text, extensions });
  const view = new EditorView({ state: newState(''), parent });
  let path = null;

  return {
    view,
    focus: () => view.focus(),
    /** Show `text` for `filePath`. Undo history and cursor survive when nothing changed. Returns true if kept. */
    open(filePath, text) {
      const norm = text.replace(/\r\n?/g, '\n');
      if (path === filePath && view.state.doc.toString() === norm) return true;
      path = filePath;
      loading = true;
      try { view.setState(newState(norm)); } finally { loading = false; }
      return false;
    },
    /** Source line (0-based, fractional) at the top of the viewport. */
    topLine() {
      const y = view.scrollDOM.getBoundingClientRect().top - view.documentTop;
      if (y <= 0) return 0;
      const block = view.lineBlockAtHeight(y);
      return view.state.doc.lineAt(block.from).number - 1 + Math.min(1, Math.max(0, (y - block.top) / (block.height || 1)));
    },
    /** Scroll so `line` (as returned by topLine) is at the top; then run `done`. */
    scrollToLine(line, done) {
      const n = Math.min(view.state.doc.lines, Math.floor(line) + 1);
      const pos = view.state.doc.line(n).from;
      if (line <= 0) view.scrollDOM.scrollTop = 0;
      else view.dispatch({ effects: EditorView.scrollIntoView(pos, { y: 'start', yMargin: 0 }) });
      view.requestMeasure({
        read: () => view.lineBlockAt(pos).height * (line - Math.floor(line)),
        write: (extra) => {
          if (line > 0) view.scrollDOM.scrollTop += extra;
          // Editor updates are not allowed while it measures; run right after, before paint.
          if (done) queueMicrotask(done);
        }
      });
    },
    /** Keep the cursor if it is on screen, otherwise move it to the first visible line. */
    placeCursor() {
      const box = view.scrollDOM.getBoundingClientRect();
      const c = view.coordsAtPos(view.state.selection.main.head);
      if (c && c.top >= box.top && c.bottom <= box.bottom) return;
      const block = view.lineBlockAtHeight(box.top - view.documentTop + 1);
      const line = view.state.doc.lineAt(block.from);
      const next = block.top < box.top - view.documentTop - 1 && line.number < view.state.doc.lines ? view.state.doc.line(line.number + 1) : line;
      view.dispatch({ selection: { anchor: next.from } });
    }
  };
}

// ── Matching the rendered preview to source lines ──

const normText = (s) => s.toLowerCase().replace(/[^\p{L}\p{N}]+/gu, '').slice(0, 24);
const normSource = (s) => normText(s.replace(/^[\s>]*(?:[-*+]|\d+[.)])\s+(?:\[[ xX]\]\s)?/, '').replace(/\]\([^)]*\)/g, ']').replace(/<[^>]+>/g, ''));

/** Pairs [source line, y offset] for the blocks of the rendered markdown in `container`, in order. */
export function previewAnchors(text, container) {
  const lines = text.split(/\r\n?|\n/).map(normSource);
  const top = container.getBoundingClientRect().top - container.scrollTop;
  const anchors = [[0, 0]];
  let at = 0;
  for (const el of container.querySelectorAll('h1,h2,h3,h4,h5,h6,p,li,pre code,tr')) {
    const want = normText(el.textContent.slice(0, 400));
    if (!want) continue;
    for (let i = at; i < lines.length; i++) {
      const l = lines[i];
      if (!l || !(l === want || (l.length >= 8 && want.startsWith(l)) || (want.length >= 8 && l.startsWith(want)))) continue;
      const y = el.getBoundingClientRect().top - top;
      const last = anchors[anchors.length - 1];
      if (i > last[0] && y > last[1]) anchors.push([i, y]);
      at = i;
      break;
    }
  }
  const last = anchors[anchors.length - 1];
  anchors.push([Math.max(lines.length, last[0] + 1), Math.max(container.scrollHeight, last[1] + 1)]);
  return anchors;
}

/** Linear interpolation through anchor pairs; `from` 0 maps line → y, 1 maps y → line. */
export function mapAnchor(anchors, value, from) {
  const to = 1 - from;
  let i = 1;
  while (i < anchors.length - 1 && anchors[i][from] <= value) i++;
  const a = anchors[i - 1], b = anchors[i];
  const t = Math.min(1, Math.max(0, (value - a[from]) / (b[from] - a[from])));
  return a[to] + t * (b[to] - a[to]);
}

// The parts of CodeMirror 6 used by ../src/md-editor.js, exposed as window.CM.
import { EditorState } from '@codemirror/state';
import { EditorView, ViewPlugin, Decoration, WidgetType, keymap } from '@codemirror/view';
import { defaultKeymap, history, historyKeymap, indentMore, indentLess } from '@codemirror/commands';
import { syntaxTree } from '@codemirror/language';
import { markdown, markdownLanguage } from '@codemirror/lang-markdown';
import { search, searchKeymap } from '@codemirror/search';

window.CM = {
  EditorState, EditorView, ViewPlugin, Decoration, WidgetType, keymap,
  defaultKeymap, history, historyKeymap, indentMore, indentLess,
  syntaxTree, markdown, markdownLanguage, search, searchKeymap
};

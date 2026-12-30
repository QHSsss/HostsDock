<template>
  <div class="editor-area" :class="{ viewer: readOnly }">
    <div v-if="!readOnly" class="toolbar" role="toolbar" aria-label="编辑选项">
      <label class="font-box" title="编辑器字体">
        <Type :size="16" />
        <select v-model="font" aria-label="选择字体">
          <option value="">等宽字体</option>
          <option v-for="name in fonts" :key="name" :value="name">{{ name }}</option>
        </select>
        <ChevronDown :size="14" />
      </label>
      <div class="stepper" title="字号 · 按住 Ctrl 滚动滚轮或按加减号缩放，Ctrl + 0 还原">
        <button class="icon-btn" :disabled="size <= 10" aria-label="缩小字体" @click="setSize(size - 1)"><Minus /></button>
        <input ref="fontInput" :value="size" type="number" min="10" max="36" aria-label="字号" @change="commitSize" @keydown.enter="fontInput?.blur()" />
        <button class="icon-btn" :disabled="size >= 36" aria-label="放大字体" @click="setSize(size + 1)"><Plus /></button>
      </div>
      <span class="divider" />
      <button class="wrap-btn" :aria-pressed="wrap" title="自动换行" @click="wrap = !wrap">
        <WrapText :size="17" /><span>自动换行</span>
      </button>
      <div class="right-tools">
        <button class="icon-btn" title="查找和替换  Ctrl + F" aria-label="查找和替换" @click="searchText"><Search /></button>
        <button class="icon-btn comment" :disabled="locked" title="切换注释  Ctrl + /" aria-label="切换注释" @click="command(toggleLineComment)"><MessageSquareCode /></button>
        <span class="divider" />
        <button class="icon-btn" :disabled="locked || !canUndo" title="撤销  Ctrl + Z" aria-label="撤销" @click="command(undo)"><Undo2 /></button>
        <button class="icon-btn" :disabled="locked || !canRedo" title="重做  Ctrl + Y" aria-label="重做" @click="command(redo)"><Redo2 /></button>
      </div>
    </div>
    <div ref="mount" class="editor-mount" :style="fontStyle" @wheel="zoom" />
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, onBeforeUnmount, shallowRef, useTemplateRef, watch } from 'vue'
import { ChevronDown, MessageSquareCode, Minus, Plus, Redo2, Search, Type, Undo2, WrapText } from '@lucide/vue'
import { Compartment, EditorState, RangeSetBuilder } from '@codemirror/state'
import { Decoration, EditorView, highlightActiveLine, highlightActiveLineGutter, keymap, lineNumbers, ViewPlugin, type Command, type ViewUpdate } from '@codemirror/view'
import { defaultKeymap, history, historyKeymap, indentWithTab, redo, redoDepth, toggleLineComment, undo, undoDepth } from '@codemirror/commands'
import { openSearchPanel, search, searchKeymap } from '@codemirror/search'
import { clampFontSize } from '../usePreferences'

const props = defineProps<{ fonts: string[], lineHeight: number, numbers: boolean, locked: boolean, readOnly?: boolean }>()
const text = defineModel<string>({ required: true })
const font = defineModel<string>('font', { required: true })
const size = defineModel<number>('size', { required: true })
const wrap = defineModel<boolean>('wrap', { required: true })
const emit = defineEmits<{ cursor: [line: number, column: number] }>()
const mount = useTemplateRef('mount')
const fontInput = useTemplateRef('fontInput')
const canUndo = shallowRef(false)
const canRedo = shallowRef(false)
const fontStyle = computed(() => ({
  '--editor-font': (font.value ? JSON.stringify(font.value) + ', ' : '') + '"Cascadia Mono", Consolas, "Microsoft YaHei UI", monospace',
  '--editor-size': size.value + 'px',
  '--editor-line-height': props.lineHeight / 100,
}))
let view: EditorView | undefined
const layout = new Compartment()
const access = new Compartment()

function setSize(value: number) {
  size.value = clampFontSize(value)
}
function commitSize() {
  if (!fontInput.value) return
  setSize(fontInput.value.valueAsNumber || size.value)
  fontInput.value.value = String(size.value)
}
function zoom(event: WheelEvent) {
  if (!event.ctrlKey || !event.deltaY || props.readOnly) return
  event.preventDefault()
  setSize(size.value - Math.sign(event.deltaY))
}
function command(run: Command) {
  if (!view || props.locked) return
  run(view)
  view.focus()
}
function searchText() {
  if (view) openSearchPanel(view)
}
defineExpose({ searchText })

const ip = Decoration.mark({ class: 'host-address' })
const comment = Decoration.mark({ class: 'host-comment' })
// 只给可见行着色，行尾注释与一行多域名都保留原始文本。
function decorate(editor: EditorView) {
  const marks = new RangeSetBuilder<Decoration>()
  let last = -1
  for (const range of editor.visibleRanges) {
    for (let pos = range.from; pos <= range.to;) {
      const line = editor.state.doc.lineAt(pos)
      pos = line.to + 1
      if (line.from === last) continue
      last = line.from
      const address = /^\s*([0-9a-fA-F:.]+)(?=\s)/.exec(line.text)
      if (address) {
        const end = line.from + address[0].length
        marks.add(end - address[1].length, end, ip)
      }
      const hash = line.text.indexOf('#')
      if (hash >= 0) marks.add(line.from + hash, line.to, comment)
    }
  }
  return marks.finish()
}
const highlights = ViewPlugin.fromClass(class {
  decorations
  constructor(editor: EditorView) { this.decorations = decorate(editor) }
  update(update: ViewUpdate) {
    if (update.docChanged || update.viewportChanged) this.decorations = decorate(update.view)
  }
}, { decorations: v => v.decorations })

function presentation() {
  return [props.numbers ? lineNumbers() : [], wrap.value ? EditorView.lineWrapping : []]
}
function updateStatus(state: EditorState) {
  const cursor = state.selection.main.head
  const line = state.doc.lineAt(cursor)
  emit('cursor', line.number, cursor - line.from + 1)
  canUndo.value = undoDepth(state) > 0
  canRedo.value = redoDepth(state) > 0
}

onMounted(() => {
  view = new EditorView({
    parent: mount.value!,
    doc: text.value,
    extensions: [
      layout.of(presentation()), access.of(EditorState.readOnly.of(props.readOnly || props.locked)),
      props.readOnly ? EditorView.editable.of(false) : history(),
      highlightActiveLine(), highlightActiveLineGutter(), highlights,
      EditorView.contentAttributes.of({ 'aria-label': props.readOnly ? '只读文件预览' : '域名配置编辑器', spellcheck: 'false', tabindex: '0' }),
      EditorState.languageData.of(() => [{ commentTokens: { line: '#' } }]),
      EditorState.phrases.of({
        Find: '查找', Replace: '替换为', next: '下一个', previous: '上一个',
        all: '全选', 'match case': '区分大小写', regexp: '正则', 'by word': '全词',
        replace: '替换', 'replace all': '全部替换', close: '关闭', 'Go to line': '跳转到行', go: '前往',
      }),
      search({ top: true }),
      keymap.of(props.readOnly ? searchKeymap : [{ key: 'Mod-h', run: openSearchPanel }, ...searchKeymap, ...historyKeymap, ...defaultKeymap, indentWithTab]),
      EditorView.updateListener.of(update => {
        if (props.readOnly) return
        if (update.docChanged) text.value = update.state.doc.toString()
        if (update.docChanged || update.selectionSet) updateStatus(update.state)
      }),
    ],
  })
  if (!props.readOnly) updateStatus(view.state)
})

watch([wrap, () => props.numbers], () => view?.dispatch({ effects: layout.reconfigure(presentation()) }))
watch(() => props.locked, value => view?.dispatch({ effects: access.reconfigure(EditorState.readOnly.of(props.readOnly || value)) }))
// 字体或行高变化后重新测量可见行，避免行号和光标沿用旧位置。
watch([size, font, () => props.lineHeight], () => view?.requestMeasure(), { flush: 'post' })
onBeforeUnmount(() => view?.destroy())
</script>

<style scoped>
.editor-area { display: flex; flex-direction: column; min-height: 0; flex: 1; }
.toolbar, .right-tools, .font-box, .stepper, .wrap-btn { display: flex; align-items: center; }
.toolbar { padding: .67rem 1.3rem; gap: .68rem; border-bottom: 1px solid var(--border); min-height: 54px; }
.font-box, .stepper { position: relative; border: 1px solid var(--control); border-radius: .46rem; height: 2.12rem; color: var(--text); }
.font-box { width: clamp(116px, 14vw, 185px); min-width: 98px; }
.font-box svg { position: absolute; pointer-events: none; color: var(--soft); }
.font-box svg:first-child { left: .6rem; }
.font-box svg:last-child { right: .54rem; }
.font-box select { cursor: pointer; height: 100%; width: 100%; padding: 0 1.65rem 0 1.92rem; appearance: none; border: none; background: transparent; text-overflow: ellipsis; }
.stepper { flex-shrink: 0; }
.stepper input { text-align: center; border: none; border-inline: 1px solid var(--border); background: none; width: 2.5rem; height: 100%; font-weight: 600; }
.stepper input::-webkit-inner-spin-button, .stepper input::-webkit-outer-spin-button { appearance: none; }
.stepper .icon-btn { width: 1.95rem; height: 100%; }
.stepper svg { width: 15px; }
.divider { width: 1px; height: 1.2rem; background: var(--border); margin-inline: .22rem; }
.wrap-btn { gap: .4rem; white-space: nowrap; border-radius: .4rem; padding: .4rem .5rem; color: var(--secondary); font-size: .84rem; }
.wrap-btn[aria-pressed=true] { background: var(--tint); color: var(--accent); }
.right-tools { margin-left: auto; gap: .22rem; }
.editor-mount { flex: 1; min-height: 0; overflow: hidden; cursor: text; }
.editor-mount :deep(.cm-editor) { height: 100%; outline: none; color: var(--text); }
.editor-mount :deep(.cm-scroller) { font: 450 var(--editor-size)/var(--editor-line-height) var(--editor-font); font-variant-ligatures: none; }
.editor-mount :deep(.cm-content) { caret-color: var(--accent); padding: .9rem 0 3rem; }
.viewer .editor-mount :deep(.cm-content) { user-select: text; caret-color: transparent; outline: none; }
.editor-mount :deep(.cm-line) { padding: 0 1.2rem; }
.editor-mount :deep(.cm-gutters) { background: var(--surface); color: var(--soft); border-right: 1px solid var(--border); }
.editor-mount :deep(.cm-lineNumbers .cm-gutterElement) { min-width: 3.5em; padding: 0 .8em; font-size: .84em; display: grid; align-content: center; }
.editor-mount :deep(.cm-activeLine), .editor-mount :deep(.cm-activeLineGutter) { background: var(--line); }
.editor-mount :deep(.cm-activeLineGutter) { color: var(--accent); }
.editor-mount :deep(.host-address) { color: var(--address); }
.editor-mount :deep(.host-comment) { color: var(--comment); }
.editor-mount :deep(.cm-panels) { background: var(--sidebar); color: var(--text); border-color: var(--border); }
.editor-mount :deep(.cm-panel.cm-search) { font: .82rem/1.7 var(--sans); padding: .4rem 2rem .4rem 1rem; cursor: default; }
.editor-mount :deep(.cm-textfield), .editor-mount :deep(.cm-button) { background: var(--surface); color: var(--text); border: 1px solid var(--control); border-radius: 5px; font: inherit; padding: .1rem .5rem; }
.editor-mount :deep(.cm-button:hover) { color: var(--accent); }
.editor-mount :deep(.cm-search label) { display: inline-flex; gap: 3px; align-items: center; }
.editor-mount :deep(.cm-searchMatch) { background: #ffbe3b66; }
.editor-mount :deep(.cm-searchMatch-selected) { background: #ff9c21b0; }
@container content (width < 41rem) {
  .toolbar { padding-inline: .8rem; gap: .44rem; }
  .wrap-btn span, .comment, .toolbar > .divider { display: none; }
  .right-tools { gap: 0; }
}
@container content (width < 30rem) {
  .right-tools .divider, .right-tools button:nth-last-child(-n+2) { display: none; }
  .font-box { width: 8rem; min-width: 0; }
}
</style>

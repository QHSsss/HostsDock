<template>
  <UpdateSettings :updates="updates" :version="version" :dirty-count="dirtyCount" :locked="!!pending" />
  <div class="settings" :inert="updates.installing">
    <label class="row">启动时检查更新<input v-model="prefs.checkOnStartup" type="checkbox" class="toggle" /></label>
    <div class="row">
      <label>主题</label>
      <div class="segmented">
        <button v-for="item in themes" :key="item.id" :aria-pressed="prefs.theme === item.id" @click="prefs.theme = item.id">
          <component :is="item.icon" :size="15" />{{ item.text }}
        </button>
      </div>
    </div>
    <div class="row">
      <label for="scale">界面缩放</label>
      <div class="scale">
        <input id="scale" v-model.number="prefs.scale" type="range" min="85" max="135" step="5" />
        <button class="link" title="恢复默认缩放" @click="prefs.scale = 100">{{ prefs.scale }}%</button>
      </div>
    </div>
    <div class="row">
      <label for="line-height">编辑器行高</label>
      <div class="scale">
        <input id="line-height" v-model.number="prefs.lineHeight" type="range" min="125" max="200" step="5" :aria-valuetext="prefs.lineHeight + '%'" />
        <button class="link" title="恢复默认行高" @click="prefs.lineHeight = editorDefaults.lineHeight">{{ prefs.lineHeight }}%</button>
      </div>
    </div>
    <label class="row">显示行号<input v-model="prefs.numbers" class="toggle" type="checkbox" /></label>
    <div class="row">
      <span>关闭窗口时</span>
      <div class="segmented">
        <button :aria-pressed="prefs.closeMode === 'tray'" @click="prefs.closeMode = 'tray'">收起到托盘</button>
        <button :aria-pressed="prefs.closeMode === 'exit'" @click="prefs.closeMode = 'exit'">退出程序</button>
      </div>
    </div>
    <p v-if="prefs.closeMode === 'tray'" class="hint">点右上角关闭后仍在后台运行。单击托盘图标可打开窗口，右键选择“退出”可彻底关闭。</p>
    <div class="row">
      <label for="autostart">开机启动并收起到托盘</label>
      <LoaderCircle v-if="pending === 'auto' || pending === 'load'" class="spin" :size="18" />
      <button v-else-if="auto === undefined" class="link" :disabled="!!pending" @click="readStartup">重试</button>
      <input v-else id="autostart" type="checkbox" :checked="auto" class="toggle" :disabled="!!pending" @click.prevent="updateStartup" />
    </div>
    <div class="row">
      <label for="hotkey">全局唤起快捷键</label>
      <div class="shortcut">
        <input id="hotkey" class="input" :value="prefs.hotkey" readonly :disabled="!!pending" placeholder="按下组合键" @keydown.prevent="shortcut" />
        <LoaderCircle v-if="pending === 'key'" class="spin" :size="17" />
        <button v-else class="icon-btn" aria-label="清除快捷键" title="清除快捷键" :disabled="!prefs.hotkey || !!pending" @click="setKey('')"><X /></button>
      </div>
    </div>
    <p class="hint">使用 Ctrl + Alt 或 Ctrl + Shift 搭配一个字母或数字。设置将自动保存在本机。</p>
    <p v-if="error" class="problem" role="alert">{{ error }}</p>
    <details @toggle="showLicenses">
      <summary>开源许可</summary>
      <p v-if="pending === 'license'">正在载入…</p>
      <pre v-else-if="licenses">{{ licenses }}</pre>
      <button v-else class="link" :disabled="!!pending" @click="readLicenses">重新读取</button>
    </details>
  </div>
</template>

<script setup lang="ts">
import { onBeforeUnmount, onMounted, shallowRef } from 'vue'
import { Laptop, LoaderCircle, Moon, Sun, X } from '@lucide/vue'
import { call } from '../desktop'
import { editorDefaults, type Preferences } from '../usePreferences'
import type { AppUpdate } from '../useAppUpdate'
import UpdateSettings from './UpdateSettings.vue'

defineProps<{ version: string, updates: AppUpdate, dirtyCount: number }>()
const prefs = defineModel<Preferences>({ required: true })
const emit = defineEmits<{ busy: [state: boolean] }>()
const themes = [
  { id: 'system', text: '系统', icon: Laptop }, { id: 'light', text: '浅色', icon: Sun }, { id: 'dark', text: '深色', icon: Moon },
] as const
const auto = shallowRef<boolean>()
const pending = shallowRef('')
const error = shallowRef('')
const licenses = shallowRef('')
const controller = new AbortController()
let alive = true

async function change(name: string, task: () => Promise<void>) {
  if (pending.value) return
  pending.value = name
  emit('busy', true)
  error.value = ''
  try { await task() }
  catch (e) { if (alive) error.value = e instanceof Error ? e.message : String(e) }
  finally {
    if (alive) { pending.value = ''; emit('busy', false) }
  }
}
function showLicenses(event: Event) {
  if ((event.target as HTMLDetailsElement).open && !licenses.value) void readLicenses()
}
function readLicenses() {
  return change('license', async () => {
    const response = await fetch('/licenses.txt', { signal: controller.signal })
    if (!response.ok) throw new Error('本地许可信息读取失败')
    const text = await response.text()
    if (alive) licenses.value = text
  })
}
function readStartup() {
  return change('load', async () => {
    const enabled = await call('Autostart')
    if (alive) auto.value = enabled
  })
}
function updateStartup() {
  const next = !auto.value
  return change('auto', async () => {
    await call('SetAutostart', next)
    if (alive) auto.value = next
  })
}
function setKey(value: string) {
  return change('key', async () => {
    await call('RegisterHotkey', value)
    if (alive) prefs.value.hotkey = value
  })
}
function shortcut(event: KeyboardEvent) {
  if (event.repeat || event.isComposing || !event.ctrlKey || event.altKey === event.shiftKey) return
  const key = event.code.replace(/^(Key|Digit)/, '')
  if (/^[A-Z0-9]$/.test(key)) void setKey('Ctrl+' + (event.altKey ? 'Alt+' : 'Shift+') + key)
}
onMounted(readStartup)
onBeforeUnmount(() => { alive = false; controller.abort() })
</script>

<style scoped>
.row, .shortcut, .segmented, .segmented button, .scale { display: flex; align-items: center; }
.row { justify-content: space-between; gap: .5rem; min-height: 3.46rem; border-top: 1px solid var(--border); }
.segmented { border-radius: .55rem; padding: .2rem; background: var(--sidebar); border: 1px solid var(--border); gap: .1rem; }
.segmented button { padding: .32rem .55rem; border-radius: .38rem; font-size: .82rem; color: var(--secondary); gap: .34rem; }
.segmented button[aria-pressed=true] { background: var(--surface); box-shadow: 0 1px 4px #0002; color: var(--accent); }
.scale { gap: .65rem; }
.scale input { width: 8.6rem; }
.scale button { min-width: 2.9rem; }
.toggle { appearance: none; cursor: pointer; width: 2.5rem; height: 1.42rem; border-radius: 3rem; background: var(--soft); padding: .18rem; }
.toggle:before { content: ''; display: block; width: 1.06rem; height: 1.06rem; border-radius: 50%; background: white; }
.toggle:checked { background: var(--accent); }
.toggle:checked:before { transform: translateX(1.08rem); }
.shortcut { gap: .25rem; }
.shortcut .input { width: 8.65rem; font: .83rem var(--mono); }
.hint { font-size: .8rem; padding: .38rem 0 .6rem; }
summary { font-size: .82rem; color: var(--accent); cursor: pointer; }
pre { margin: .55rem 0 0; padding: .8rem; font: .77rem/1.54 var(--mono); background: var(--sidebar); max-height: 25vh; white-space: pre-wrap; user-select: text; overflow: auto; }
</style>

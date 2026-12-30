import { onBeforeUnmount, reactive, watch } from 'vue'

export interface Preferences {
  font: string
  size: number
  lineHeight: number
  wrap: boolean
  numbers: boolean
  scale: number
  theme: 'system' | 'light' | 'dark'
  closeMode: 'tray' | 'exit'
  hotkey: string
  checkOnStartup: boolean
}

export const editorDefaults = { size: 18, lineHeight: 165 } as const

export function clampFontSize(value: number) {
  return Number.isFinite(value) ? Math.max(10, Math.min(36, Math.round(value))) : editorDefaults.size
}

const defaults: Preferences = {
  font: '', ...editorDefaults, wrap: true, numbers: true, scale: 100,
  theme: 'system', closeMode: 'tray', hotkey: '', checkOnStartup: false,
}

export function readPreferences(saved: Partial<Preferences>) {
  const prefs = { ...defaults }
  for (const [key, value] of Object.entries(defaults)) {
    const field = key as keyof Preferences
    if (typeof saved[field] === typeof value) Object.assign(prefs, { [field]: saved[field] })
  }
  // 旧版会自动写入 closeToTray=false，升级时统一改为收起，后续明确选择退出才记住。
  prefs.closeMode = saved.closeMode === 'exit' ? 'exit' : 'tray'
  prefs.size = clampFontSize(prefs.size)
  prefs.lineHeight = Math.max(125, Math.min(200, prefs.lineHeight))
  prefs.scale = Math.max(85, Math.min(135, prefs.scale))
  return prefs
}

export function usePreferences(report: (message: string) => void) {
  let initial = { ...defaults }
  try {
    initial = readPreferences(JSON.parse(localStorage.getItem('appearance') ?? '{}'))
  } catch {
    report('外观设置读取失败，已使用默认值')
  }
  const prefs = reactive(initial)
  const darkMode = window.matchMedia('(prefers-color-scheme: dark)')
  function applyTheme() {
    document.documentElement.dataset.theme = prefs.theme === 'system' ? (darkMode.matches ? 'dark' : 'light') : prefs.theme
  }
  darkMode.addEventListener('change', applyTheme)
  onBeforeUnmount(() => darkMode.removeEventListener('change', applyTheme))
  watch(prefs, current => {
    applyTheme()
    document.documentElement.style.fontSize = current.scale + '%'
    try { localStorage.setItem('appearance', JSON.stringify(current)) }
    catch { report('设置无法保存，退出后将恢复默认值') }
  }, { immediate: true })
  return prefs
}

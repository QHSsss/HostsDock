import { computed, onBeforeUnmount, onMounted, reactive, shallowRef } from 'vue'
import { bringToFront, call, desktopEvents, type Library, type Machine, type Preview, type Profile } from './desktop'
import { clampFontSize, editorDefaults, usePreferences } from './usePreferences'
import { useAppUpdate } from './useAppUpdate'

type Panel =
  | { kind: 'form', title: string, seed: Profile }
  | { kind: 'preview', title: string, data: Preview }
  | { kind: 'snapshots', title: string, page: 'current' | 'history' }
  | { kind: 'remove', title: string, profile: Profile }
  | { kind: 'settings' | 'exit', title: string }

function message(error: unknown) {
  return error instanceof Error ? error.message : String(error)
}

export function useWorkspace() {
  const library = shallowRef<Library>({ profiles: [], revision: '' })
  const machine = shallowRef<Machine>({ active: '', revision: '', changed: false, commonChanged: false, missingGap: false, problem: '' })
  const version = shallowRef('')
  const selected = shallowRef('')
  const fonts = shallowRef<string[]>([])
  const panel = shallowRef<Panel>()
  const busy = shallowRef('')
  const loadingError = shallowRef('')
  const modalError = shallowRef('')
  const notice = shallowRef<{ text: string, error: boolean }>()
  const refreshing = shallowRef(false)
  const drafts = reactive<Record<string, string>>({})
  let timer: number | undefined
  let alive = true
  let generation = 0
  let offDesktop: (() => void) | undefined

  function notify(text: string, error = false) {
    clearTimeout(timer)
    notice.value = { text, error }
    if (!error) timer = window.setTimeout(() => { notice.value = undefined }, 3300)
  }
  const prefs = usePreferences(text => notify(text, true))
  const profiles = computed(() => library.value.profiles)
  const current = computed(() => profiles.value.find(p => p.id === selected.value))
  const dirty = computed(() => Object.keys(drafts))
  const updates = useAppUpdate(dirty)
  const activeName = computed(() => {
    if (machine.value.problem) return '状态未知'
    if (!machine.value.active) return '系统原有配置'
    return profiles.value.find(p => p.id === machine.value.active)?.name ?? '备份配置'
  })
  const content = computed({
    get: () => drafts[selected.value] ?? current.value?.content ?? '',
    set: (value: string) => {
      if (value === current.value?.content) delete drafts[selected.value]
      else drafts[selected.value] = value
    },
  })
  // 更新公共规则不能顺带保存或应用生效环境里的草稿。
  const unsavedTarget = computed(() => dirty.value.includes(selected.value) || dirty.value.includes('common'))

  function open(next?: Panel) {
    const leavingSnapshots = panel.value?.kind === 'snapshots' && !next
    modalError.value = ''
    panel.value = next
    if (leavingSnapshots && !busy.value) void refresh()
  }

  // 共享写操作互斥；刷新状态的旧请求也不能盖掉刚写入的新结果。
  async function perform(kind: string, task: () => Promise<void>) {
    if (busy.value || !alive) return
    generation++
    refreshing.value = false
    busy.value = kind
    notice.value = undefined
    modalError.value = ''
    try { await task() }
    catch (error) {
      if (!alive) return
      if (kind === 'load') loadingError.value = message(error)
      else if (panel.value) modalError.value = message(error)
      else notify(message(error), true)
    } finally {
      if (alive) busy.value = ''
    }
  }
  async function refresh() {
    if (busy.value || panel.value || !library.value.revision) return
    const ticket = ++generation
    refreshing.value = true
    try {
      const result = await call('Inspect')
      if (alive && ticket === generation) machine.value = result
    } catch (error) {
      if (alive && ticket === generation) notify(message(error), true)
    } finally {
      if (alive && ticket === generation) refreshing.value = false
    }
  }
  function load() {
    return perform('load', async () => {
      loadingError.value = ''
      const [lib, system, fontList, release] = await Promise.all([call('Open'), call('Inspect'), call('Fonts'), call('Ready')])
      if (!alive) return
      version.value = release
      library.value = lib
      machine.value = system
      fonts.value = fontList
      selected.value = lib.profiles.find(p => p.id === system.active)?.id ?? lib.profiles[1]?.id ?? 'common'
      // 自动检查只展示新版提示，不下载、不阻塞工作区，也不改动系统文件。
      if (prefs.checkOnStartup) void updates.check()
      if (prefs.hotkey) {
        try { await call('RegisterHotkey', prefs.hotkey) }
        catch (error) { if (alive) notify(message(error), true) }
      }
    })
  }
  function select(id: string) {
    if (!busy.value && !panel.value) selected.value = id
  }

  function edit(mode: 'new' | 'copy' | 'rename' | 'import', item = current.value, imported?: Pick<Profile, 'name' | 'content'>) {
    if (mode === 'rename' && item) { open({ kind: 'form', title: '名称与颜色', seed: item }); return }
    const id = Array.from(crypto.getRandomValues(new Uint8Array(12)), b => b.toString(16).padStart(2, '0')).join('')
    const copy = mode === 'copy'
    const seed: Profile = {
      id, color: copy && item ? item.color : 'blue',
      name: imported?.name ?? (copy ? (item?.name.slice(0, 54) ?? '') + ' 副本' : ''),
      content: imported?.content ?? (copy ? content.value : ''),
    }
    open({ kind: 'form', title: copy ? '复制配置' : imported ? '导入配置' : '新增配置', seed })
  }

  async function persist(profiles: Profile[], removedIndex?: number) {
    const result = await call('Save', { profiles, revision: library.value.revision })
    if (!alive) return
    library.value = result
    for (const id of dirty.value) {
      const saved = result.profiles.find(p => p.id === id)
      if (!saved || saved.content === drafts[id]) delete drafts[id]
    }
    if (removedIndex !== undefined) {
      // 删除未生效的配置无需重读系统。列表与选中项同时更新，避免编辑区短暂变空。
      if (!current.value) selected.value = result.profiles[Math.min(removedIndex, result.profiles.length - 1)].id
      return
    }
    if (machine.value.active) {
      const status = await call('Inspect')
      if (alive) machine.value = status
    }
  }

  function saveProfile(item: Profile) {
    return perform('profile', async () => {
      const items = [...profiles.value]
      const index = items.findIndex(p => p.id === item.id)
      if (index < 0) items.push(item)
      else items[index] = item
      await persist(items)
      if (!alive) return
      selected.value = item.id
      open()
      notify('配置已保存')
    })
  }
  function confirmRemoval(profile: Profile) {
    if (!alive || busy.value || panel.value || profile.id === 'common' || profile.id === machine.value.active) return
    open({ kind: 'remove', title: '删除配置', profile })
  }
  function remove() {
    if (panel.value?.kind !== 'remove') return
    // 侧栏可直接删除未选中的条目，提交时只认确认框里的配置编号。
    const { id } = panel.value.profile
    return perform('remove', async () => {
      const items = [...profiles.value]
      const index = items.findIndex(item => item.id === id)
      if (index <= 0) throw new Error('请选择有效的环境配置')
      if (id === machine.value.active) throw new Error('请先停用当前环境，再删除配置')
      items.splice(index, 1)
      await persist(items, index)
      if (!alive) return
      open()
      notify('配置已删除')
    })
  }
  function reorder(from: string, to: string) {
    const items = [...profiles.value]
    const i = items.findIndex(p => p.id === from)
    const j = items.findIndex(p => p.id === to)
    if (i < 1 || j < 1 || i === j) return
    items.splice(j, 0, items.splice(i, 1)[0])
    return perform('order', () => persist(items))
  }

  function save() {
    if (!dirty.value.includes(selected.value) || !current.value) return
    const item = { ...current.value, content: content.value }
    return perform('save', async () => {
      await persist(profiles.value.map(p => p.id === item.id ? item : p))
      if (alive) notify('已保存到本地，系统配置保持不变')
    })
  }
  function importFile() {
    return perform('file', async () => {
      const data = await call('Import')
      if (alive && data.name) edit('import', undefined, data)
    })
  }
  function exportFile() {
    if (!current.value) return
    const item = { ...current.value, content: content.value }
    return perform('export', async () => {
      if (await call('Export', item) && alive) notify('配置已导出')
    })
  }
  function preview(id: string) {
    return perform(id ? 'preview' : 'disable', async () => {
      if (id && unsavedTarget.value) {
        // 仅保存此次参与合并的草稿，其他环境中的未保存内容原样保留。
        await persist(profiles.value.map(p => (p.id === id || p.id === 'common') && p.id in drafts ? { ...p, content: drafts[p.id] } : p))
        if (!alive) return
      }
      const data = await call('Preview', id, null, machine.value.revision, library.value.revision)
      const title = data.common ? '预览公共规则' : data.target ? '预览整份替换' : '预览停用与还原'
      if (alive) open({ kind: 'preview', title, data })
    })
  }
  function apply(token: string) {
    const restoring = panel.value?.kind === 'snapshots'
    const commonOnly = panel.value?.kind === 'preview' && !!panel.value.data.common
    return perform('apply', async () => {
      try {
        const result = await call('Apply', token)
        if (!alive) return
        machine.value = result.machine
        open()
        if (result.cancelled) notify('已取消授权，系统文件未修改')
        else if (result.warning) notify(result.warning, true)
        else if (restoring) notify('恢复成功，恢复前的系统文件已自动备份')
        else if (commonOnly) notify(result.machine.active ? '公共规则已更新，其他规则保持不变' : '已移除公共规则，原有内容已还原')
        else notify(result.machine.active ? '已应用配置并刷新解析缓存' : '已停用全部规则，切换前的原文件已还原')
      } catch (error) {
        if (!alive) return
        open()
        try {
          const status = await call('Inspect')
          if (alive) machine.value = status
        } catch { /* 保留切换失败的具体原因 */ }
        throw error
      }
    })
  }

  function requestClose(exit: boolean) {
    if (busy.value || updates.installing) return
    if (!exit && prefs.closeMode === 'tray') {
      void call('Close', true).catch(error => { if (alive) notify(message(error), true) })
      return
    }
    if (dirty.value.length) {
      void bringToFront()
      open({ kind: 'exit', title: '有未保存的修改' })
    } else void call('Close', false)
  }
  function close(saveAll: boolean) {
    return perform(saveAll ? 'save-all' : 'exit', async () => {
      if (saveAll) await persist(profiles.value.map(p => ({ ...p, content: drafts[p.id] ?? p.content })))
      if (alive) await call('Close', false)
    })
  }
  function traySwitch(id: string) {
    if (busy.value || panel.value) return
    if (id && !profiles.value.some(p => p.id === id)) return
    if (id) selected.value = id
    if (id && unsavedTarget.value) { notify('目标环境或公共规则有未保存内容，请先核对并保存'); return }
    void preview(id)
  }
  function keyboard(e: KeyboardEvent) {
    if (!e.ctrlKey || e.altKey || e.isComposing || panel.value || !current.value) return
    const key = e.key.toLowerCase()
    // 主键盘上的加号通常需要按住 Shift，兼容直接按等号和小键盘加号。
    if (key === '+' || key === '=' || key === '-' || key === '0') {
      e.preventDefault()
      prefs.size = key === '0' ? editorDefaults.size : clampFontSize(prefs.size + (key === '-' ? -1 : 1))
      return
    }
    if (key === 's' || key === 'n') {
      e.preventDefault()
      if (busy.value || e.repeat) return
      if (key === 's') void save()
      else edit('new')
    }
  }

  onMounted(() => {
    offDesktop = desktopEvents(traySwitch, requestClose)
    window.addEventListener('focus', refresh)
    window.addEventListener('keydown', keyboard)
    void load()
  })
  onBeforeUnmount(() => {
    alive = false
    generation++
    clearTimeout(timer)
    offDesktop?.()
    window.removeEventListener('focus', refresh)
    window.removeEventListener('keydown', keyboard)
  })

  return {
    activeName, apply, busy, close, confirmRemoval, content, current, dirty, edit, exportFile, fonts,
    importFile, library, load, loadingError, machine, modalError, notice, open, panel, prefs,
    preview, profiles, refresh, refreshing, remove, reorder, save, saveProfile, select, selected,
    unsavedTarget, updates, version,
  }
}

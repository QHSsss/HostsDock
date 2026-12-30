import { computed, onBeforeUnmount, reactive, shallowRef, type ComputedRef } from 'vue'
import { call, updateProgress, type UpdateInfo } from './desktop'

type Phase = 'idle' | 'checking' | 'current' | 'available' | 'downloading' | 'verifying' | 'restarting' | 'error'

export function useAppUpdate(dirty: ComputedRef<string[]>) {
  const phase = shallowRef<Phase>('idle')
  const release = shallowRef<UpdateInfo | null>(null)
  const progress = shallowRef(0)
  const error = shallowRef('')
  const installing = computed(() => ['downloading', 'verifying', 'restarting'].includes(phase.value))
  let alive = true
  let cancelled = false
  let pending: { cancel(): Promise<void> } | undefined
  let offProgress: (() => void) | undefined

  async function check() {
    if (!alive || phase.value === 'checking' || installing.value) return
    phase.value = 'checking'
    error.value = ''
    release.value = null
    try {
      const request = call('CheckForUpdate')
      pending = request
      const result = await request
      if (!alive) return
      release.value = result
      phase.value = result ? 'available' : 'current'
    } catch (e) {
      if (!alive) return
      phase.value = 'error'
      error.value = e instanceof Error ? e.message : String(e)
    } finally {
      pending = undefined
    }
  }

  async function install() {
    if (!alive || phase.value !== 'available' || !release.value || dirty.value.length) return
    const { version } = release.value
    cancelled = false
    progress.value = 0
    phase.value = 'downloading'
    try {
      offProgress = updateProgress(percent => {
        if (!alive || cancelled || phase.value !== 'downloading') return
        progress.value = Math.max(progress.value, percent)
        if (progress.value === 100) phase.value = 'verifying'
      })
      const download = call('DownloadUpdate', version)
      pending = download
      await download
      pending = undefined
      if (!alive) return
      // 在重启边界再次检查草稿，避免下载期间出现的修改被丢弃。
      if (cancelled || dirty.value.length) { phase.value = 'available'; return }
      phase.value = 'restarting'
      await call('InstallUpdate', version)
    } catch (e) {
      if (!alive) return
      if (cancelled) { phase.value = 'available'; return }
      phase.value = 'error'
      release.value = null
      error.value = e instanceof Error ? e.message : String(e)
    } finally {
      pending = undefined
      offProgress?.()
      offProgress = undefined
    }
  }

  function cancel() {
    if (phase.value !== 'downloading' || cancelled) return
    cancelled = true
    void pending?.cancel().catch(() => {})
  }

  onBeforeUnmount(() => {
    alive = false
    offProgress?.()
    offProgress = undefined
    void pending?.cancel().catch(() => {})
  })
  return reactive({ phase, release, progress, error, installing, check, install, cancel })
}

export type AppUpdate = ReturnType<typeof useAppUpdate>

<template>
  <section class="updates" aria-label="软件更新">
    <div class="summary">
      <img src="../../../winres/icon.svg" alt="" width="44" height="44" />
      <div class="identity">
        <strong>HostsDock</strong>
        <span>当前版本 {{ version }}</span>
      </div>
      <button v-if="!updates.installing" class="btn check" :disabled="locked || updates.phase === 'checking'" @click="updates.check">
        <LoaderCircle v-if="updates.phase === 'checking'" class="spin" /><RefreshCw v-else />
        {{ updates.phase === 'checking' ? '检查中…' : updates.phase === 'error' ? '重试' : '检查更新' }}
      </button>
    </div>
    <div aria-live="polite">
      <p v-if="updates.phase === 'current'" class="current"><CircleCheck :size="15" />已是最新版本</p>
      <p v-else-if="updates.error" class="problem">{{ updates.error }}</p>
      <div v-else-if="updates.release" class="release">
        <div class="release-row">
          <strong>发现新版 {{ updates.release.version }}</strong>
          <span>{{ (updates.release.size / 1048576).toFixed(1) }} MB</span>
        </div>
        <template v-if="updates.installing">
          <progress :value="updates.progress" max="100" aria-label="下载进度" />
          <div class="release-row">
            <span class="activity"><LoaderCircle class="spin" :size="15" />{{ progressLabel }}</span>
            <button v-if="updates.phase === 'downloading'" class="link" @click="updates.cancel">取消下载</button>
          </div>
        </template>
        <template v-else>
          <p v-if="dirtyCount" class="unsaved">有 {{ dirtyCount }} 份未保存的配置，请先保存再更新。</p>
          <p v-else>下载校验通过后自动重启，保留配置、设置和备份。</p>
          <button class="btn primary" :disabled="locked || dirtyCount > 0" @click="updates.install">
            <Download />更新并重启
          </button>
        </template>
      </div>
    </div>
  </section>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { CircleCheck, Download, LoaderCircle, RefreshCw } from '@lucide/vue'
import type { AppUpdate } from '../useAppUpdate'

const props = defineProps<{ version: string, updates: AppUpdate, dirtyCount: number, locked: boolean }>()
const progressLabel = computed(() => {
  if (props.updates.phase === 'restarting') return '校验通过，正在重启…'
  if (props.updates.phase === 'verifying') return '正在校验更新包…'
  return '正在下载 ' + props.updates.progress + '%'
})
</script>

<style scoped>
.updates { padding: .3rem 0 .96rem; font-size: .83rem; color: var(--secondary); overflow-wrap: anywhere; }
.summary, .release-row, .current, .activity { display: flex; align-items: center; gap: .5rem; }
.summary { gap: .72rem; }
.summary img { flex: none; width: 2.7rem; height: 2.7rem; }
.identity { min-width: 0; display: grid; flex: 1; line-height: 1.45; }
.identity strong { font-weight: 650; color: var(--text); font-size: 1.04rem; }
.identity span { font-size: .8rem; }
.check { padding: .36rem .7rem; min-height: 2.12rem; font-size: .82rem; }
.check svg { width: .92rem; height: .92rem; }
.current, .problem, .release { margin-top: .75rem; }
.current { gap: .32rem; color: var(--good); }
.release { background: var(--tint); border-radius: .64rem; padding: .78rem .88rem; }
.release-row { justify-content: space-between; flex-wrap: wrap; }
.release-row strong { font-size: .9rem; font-weight: 630; color: var(--accent); }
.release-row span { font-variant-numeric: tabular-nums; }
.release p { margin: .26rem 0 .65rem; }
.release .btn { width: 100%; }
.unsaved { color: var(--amber); }
progress { display: block; height: .45rem; width: 100%; margin: .65rem 0; border: 0; border-radius: .4rem; overflow: hidden; }
progress::-webkit-progress-bar { background: var(--control); }
progress::-webkit-progress-value { background: var(--accent); border-radius: .4rem; }
</style>

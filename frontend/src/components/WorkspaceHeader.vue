<template>
  <header class="workspace-header">
    <div class="profile-title">
      <h1 class="ellipsis" :title="profile.name">{{ profile.name }}</h1>
      <span v-if="dirty" class="badge modified">未保存</span>
      <span v-else-if="active && changed" class="badge modified">待应用</span>
      <span v-else-if="active" class="badge enabled">生效中</span>
      <span v-else class="badge">预览中</span>
    </div>
    <div class="actions">
      <div class="more" ref="more" @keydown.esc="expanded = false">
        <button class="icon-btn" :disabled="!!busy" title="更多操作" aria-label="更多操作" :aria-expanded="expanded" @click="expanded = !expanded">
          <LoaderCircle v-if="busy === 'export'" class="spin" /><Ellipsis v-else />
        </button>
        <div v-if="expanded" class="menu" @click="expanded = false">
          <button v-if="profile.id !== 'common'" @click="emit('rename')"><Pencil />名称与颜色</button>
          <button @click="emit('copy')"><Copy />复制为新配置</button>
          <button @click="emit('export')"><Download />导出当前内容</button>
          <button v-if="profile.id !== 'common'" class="danger" :disabled="active" :title="active ? '请先停用该配置' : ''" @click="emit('remove')"><Trash2 />删除配置</button>
        </div>
      </div>
      <button class="btn save" :disabled="!!busy || !dirty" title="仅保存到本地  Ctrl + S" @click="emit('save')">
        <LoaderCircle v-if="busy === 'save'" class="spin" /><Save v-else /><span>保存</span>
      </button>
      <button class="btn primary" :disabled="!!busy || unavailable || (active && !changed && !unsavedTarget && !addGap)"
              :title="profile.id === 'common' ? '只更新公共规则，保留正在生效的环境' : '先预览整份 hosts，确认替换后才会写入'" @click="emit('preview')">
        <LoaderCircle v-if="busy === 'preview'" class="spin" /><Play v-else />
        <template v-if="addGap">补上空行</template>
        <template v-else-if="profile.id === 'common'">{{ dirty ? '保存并应用公共规则' : '应用公共规则' }}</template>
        <template v-else>{{ unsavedTarget ? '保存并应用' : '应用此配置' }}</template>
      </button>
    </div>
  </header>
</template>

<script setup lang="ts">
import { onBeforeUnmount, onMounted, shallowRef, useTemplateRef } from 'vue'
import { Copy, Download, Ellipsis, LoaderCircle, Pencil, Play, Save, Trash2 } from '@lucide/vue'
import type { Profile } from '../desktop'

defineProps<{ profile: Profile, busy: string, active: boolean, changed: boolean, dirty: boolean, unsavedTarget: boolean, unavailable: boolean, addGap: boolean }>()
const emit = defineEmits<{ rename: [], copy: [], remove: [], export: [], save: [], preview: [] }>()
const expanded = shallowRef(false)
const more = useTemplateRef('more')
function dismiss(event: Event) {
  if (!more.value?.contains(event.target as Node)) expanded.value = false
}
onMounted(() => {
  document.addEventListener('pointerdown', dismiss)
  document.addEventListener('focusin', dismiss)
})
onBeforeUnmount(() => {
  document.removeEventListener('pointerdown', dismiss)
  document.removeEventListener('focusin', dismiss)
})
</script>

<style scoped>
.workspace-header, .profile-title, .actions, .menu button { display: flex; align-items: center; }
.workspace-header { flex-shrink: 0; justify-content: space-between; min-height: 4.75rem; gap: 1rem; padding: 1.04rem 1.34rem 1rem 1.56rem; border-bottom: 1px solid var(--border); }
.profile-title { gap: .72rem; min-width: 0; }
h1 { font-size: 1.36rem; letter-spacing: -.018em; font-weight: 660; }
.badge { padding: .21rem .5rem; border-radius: .34rem; font-size: .75rem; font-weight: 550; background: var(--tint); color: var(--accent); flex: none; }
.badge.enabled { background: var(--good-bg); color: var(--good); }
.badge.modified { background: var(--amber-bg); color: var(--amber); }
.actions { gap: .64rem; flex-shrink: 0; }
.more { position: relative; }
.menu { display: grid; position: absolute; top: calc(100% + .48rem); right: 0; width: 11.5rem; z-index: 5; background: var(--surface); border: 1px solid var(--border); box-shadow: 0 8px 24px #131f411b; border-radius: .65rem; padding: .34rem; }
.menu button { text-align: left; padding: .56rem .67rem; gap: .58rem; border-radius: .4rem; font-size: .86rem; }
.menu svg { width: 16px; height: 16px; }
.menu .danger { color: var(--bad); }
.menu button:enabled:hover { background: var(--hover); }
@container content (width < 41rem) {
  .workspace-header { padding: .8rem .95rem; gap: .45rem; min-height: 4rem; }
  .actions { gap: .36rem; }
  .actions .btn { padding: .5rem .65rem; }
  .profile-title { gap: .44rem; }
  h1 { font-size: 1.12rem; }
  .save span { display: none; }
  .menu { left: 0; }
}
@container content (width < 30rem) {
  .badge { display: none; }
  .actions .primary svg:not(.spin) { display: none; }
}
</style>

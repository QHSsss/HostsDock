<template>
  <aside class="sidebar">
    <div class="sidebar-title">
      <h2>环境配置</h2>
      <button class="icon-btn add" title="新增配置  Ctrl + N" aria-label="新增配置" :disabled="!!busy" @click="emit('create')"><Plus /></button>
    </div>
    <button class="system-file" :disabled="!!busy" title="查看完整系统文件，或另存为环境配置" @click="emit('snapshots', 'current')">
      <FileText :size="17" />读取当前 hosts<ChevronRight :size="15" />
    </button>
    <label class="filter">
      <Search :size="16" />
      <input v-model.trim="query" type="search" placeholder="搜索配置或域名" aria-label="搜索配置或域名" />
    </label>
    <nav class="profiles" aria-label="配置列表">
      <button class="profile common" :class="{ selected: selected === 'common' }" :disabled="!!busy" @click="emit('select','common')">
        <Layers :size="18" /><span>公共规则</span><i v-if="dirty.includes('common')" title="未保存" />
      </button>
      <div class="separator" />
      <div v-for="item in filtered" :key="item.id" class="profile"
           :class="{ selected: item.id === selected, 'drop-target': over === item.id }"
           :draggable="!query && !busy" @dragstart="startDrag($event, item.id)" @dragover.prevent="dragOver(item.id)"
           @dragend="endDrag" @drop.prevent="drop(item.id)">
        <button class="select-profile" :title="item.name" :disabled="!!busy" :aria-pressed="item.id === selected" @click="emit('select', item.id)">
          <Monitor :size="18" :class="item.color" />
          <span class="ellipsis">{{ item.name }}</span>
          <i v-if="dirty.includes(item.id)" title="未保存" />
          <span v-if="item.id === active" class="active-tag"><span class="dot" />生效中</span>
        </button>
        <button class="icon-btn profile-action" :disabled="!!busy" title="名称与颜色" :aria-label="'编辑 ' + item.name" @click="emit('rename', item)"><Pencil /></button>
        <button class="icon-btn profile-action delete-profile" :disabled="!!busy || item.id === active"
                :title="item.id === active ? '请先在底部点击「全部停用」，再删除此配置' : '删除配置'"
                :aria-label="'删除配置 ' + item.name" @click="emit('remove', item)"><Trash2 /></button>
      </div>
      <div v-if="!filtered.length" class="empty-filter">
        <span>{{ query ? '没有匹配的配置' : '还没有环境配置' }}</span>
        <button class="link" :disabled="!!busy" @click="query ? query = '' : emit('create')">{{ query ? '清空搜索' : '新增配置' }}</button>
      </div>
    </nav>
    <div class="sidebar-footer">
      <button :disabled="!!busy" @click="emit('import')">
        <LoaderCircle v-if="busy === 'file'" :size="18" class="spin" /><Import v-else :size="18" />从文件导入
      </button>
      <button :disabled="!!busy" @click="emit('snapshots', 'history')"><History :size="18" />备份与恢复</button>
      <button :disabled="!!busy" @click="emit('settings')">
        <Settings :size="18" />设置
        <span v-if="newVersion" class="version available" :title="'发现新版本 ' + newVersion">有新版</span>
        <span v-else class="version ellipsis" :title="version">{{ version }}</span>
      </button>
    </div>
  </aside>
</template>

<script setup lang="ts">
import { computed, shallowRef, watch } from 'vue'
import { ChevronRight, FileText, History, Import, Layers, LoaderCircle, Monitor, Pencil, Plus, Search, Settings, Trash2 } from '@lucide/vue'
import type { Profile } from '../desktop'

const props = defineProps<{ profiles: Profile[], selected: string, active: string, busy: string, dirty: string[], version: string, newVersion?: string }>()
const emit = defineEmits<{
  create: [], select: [id: string], rename: [item: Profile], remove: [item: Profile], reorder: [from: string, to: string],
  import: [], snapshots: [page: 'current' | 'history'], settings: []
}>()
const query = shallowRef('')
const dragged = shallowRef('')
const over = shallowRef('')
const filtered = computed(() => {
  const term = query.value.toLowerCase()
  return props.profiles.filter(p => p.id !== 'common' && (!term || p.name.toLowerCase().includes(term) || p.content.toLowerCase().includes(term)))
})
watch(() => props.selected, id => {
  if (!filtered.value.some(item => item.id === id)) query.value = ''
})
function startDrag(event: DragEvent, id: string) {
  if (props.busy || query.value || !event.dataTransfer) { event.preventDefault(); return }
  dragged.value = id
  event.dataTransfer.effectAllowed = 'move'
  event.dataTransfer.setData('application/x-hostsdock', id)
}
function dragOver(id: string) {
  if (dragged.value && id !== dragged.value) over.value = id
}
function drop(id: string) {
  if (dragged.value && id !== dragged.value && !props.busy) emit('reorder', dragged.value, id)
  endDrag()
}
function endDrag() {
  over.value = ''
  dragged.value = ''
}
</script>

<style scoped>
.sidebar { background: var(--sidebar); border-right: 1px solid var(--border); display: flex; flex-direction: column; gap: .88rem; min-height: 0; padding: 1.18rem .8rem .72rem; }
.sidebar-title, .profile, .select-profile, .sidebar-footer button, .filter, .active-tag { display: flex; align-items: center; }
.sidebar-title { justify-content: space-between; padding-left: .6rem; }
h2 { font-size: 1.04rem; font-weight: 650; letter-spacing: .015em; }
.add { background: var(--surface); border: 1px solid var(--control); color: var(--accent); }
.system-file { display: flex; align-items: center; gap: .54rem; margin: 0 .18rem; padding: .68rem .64rem; border: 1px solid var(--control); border-radius: .56rem; background: var(--surface); color: var(--accent); font-size: .87rem; font-weight: 600; white-space: nowrap; }
.system-file:hover { background: var(--tint); border-color: var(--accent); }
.system-file svg:last-child { margin-left: auto; }
.filter { background: var(--surface); min-height: 2.34rem; margin: 0 .22rem; border-radius: .55rem; border: 1px solid var(--control); padding: 0 .64rem; gap: .45rem; color: var(--soft); }
.filter:focus-within { border-color: var(--accent); box-shadow: 0 0 0 3px var(--tint); }
.filter input { width: 100%; min-width: 0; background: transparent; border: none; outline: none; font-size: .83rem; color: var(--text); }
.profiles { flex: 1; overflow: auto; min-height: 4rem; padding: .12rem; }
.profile { min-height: 2.82rem; border-radius: .58rem; margin-bottom: .24rem; position: relative; color: var(--text); font-size: .91rem; }
.profile:hover, .sidebar-footer button:hover { background: var(--hover); }
.profile.selected { background: var(--selected); font-weight: 600; color: var(--accent); }
.profile.selected:before { content: ''; width: 3px; height: 49%; border-radius: 0 4px 4px 0; position: absolute; left: 0; background: var(--accent); }
.select-profile, .common { gap: .65rem; min-width: 0; text-align: left; width: 100%; padding: .75rem .72rem; }
.select-profile { padding-right: .28rem; }
.common { color: var(--secondary); }
.profile i { display: block; height: 6px; width: 6px; border-radius: 50%; background: var(--amber); flex: none; }
.active-tag { gap: .26rem; margin-left: auto; white-space: nowrap; color: var(--good); font-weight: 500; font-size: .7rem; }
.profile-action { width: 1.65rem; height: 1.65rem; color: var(--secondary); }
.profile-action svg { width: .9rem; height: .9rem; }
.delete-profile { margin-right: .22rem; }
.delete-profile:enabled:hover, .delete-profile:focus-visible { color: var(--bad); background: var(--bad-bg); }
@media (hover: hover) {
  .profile:not(.selected):not(:hover):not(:focus-within) .profile-action { position: absolute; right: 0; opacity: 0; pointer-events: none; }
}
.profile.drop-target { box-shadow: inset 0 2px var(--accent); }
.separator { height: 1px; margin: .72rem .45rem; background: var(--border); }
.empty-filter { text-align: center; color: var(--soft); padding: 1.3rem .3rem; font-size: .84rem; display: grid; gap: .5rem; }
.sidebar-footer { border-top: 1px solid var(--border); padding: .56rem .1rem 0; }
.sidebar-footer button { width: 100%; padding: .7rem .76rem; gap: .7rem; text-align: left; border-radius: .5rem; font-size: .9rem; color: var(--secondary); }
.version { margin-left: auto; color: var(--soft); font: 400 .72rem var(--mono); }
.version.available { background: var(--tint); color: var(--accent); font: 600 .73rem var(--sans); border-radius: .35rem; padding: .13rem .46rem; }
@media (max-width: 960px) {
  .sidebar { padding-inline: .5rem; }
  .active-tag { font-size: 0; gap: 0; }
  .select-profile { gap: .5rem; }
  .profile-action { width: min(1.65rem, 28px); }
  .system-file { padding-inline: .47rem; gap: .32rem; font-size: min(.87rem, 16px); }
}
@media (max-height: 640px) {
  .sidebar { gap: .55rem; padding-block: .6rem; }
  .sidebar-footer button { padding-block: .48rem; }
}
</style>

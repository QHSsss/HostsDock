<template>
  <div v-if="!current || loadingError" class="loading-screen">
    <template v-if="loadingError">
      <CircleAlert :size="36" />
      <h1>无法加载配置</h1><p class="problem">{{ loadingError }}</p>
      <button class="btn" :disabled="!!busy" @click="load"><RefreshCw :class="{ spin: !!busy }" />重新加载</button>
    </template>
    <template v-else><LoaderCircle class="spin" :size="28" />正在读取本地配置…</template>
  </div>
  <div v-else class="app-layout" :aria-busy="!!busy">
    <ProfileSidebar :profiles="profiles" :selected="selected" :dirty="dirty" :active="machine.active" :busy="busy" :version="version"
                    @create="edit('new')" @rename="edit('rename', $event)" @select="select" @reorder="reorder"
                    @import="open({ kind: 'import', title: '导入配置' })" @history="history" @settings="open({ kind: 'settings', title: '设置' })" />
    <main>
      <WorkspaceHeader :profile="current" :busy="busy" :dirty="dirty.includes(selected)" :unsaved-target="unsavedTarget"
                       :active="machine.active === selected" :changed="machine.changed" :unavailable="!!machine.problem || !machine.revision"
                       @rename="edit('rename')" @copy="edit('copy')" @export="exportFile" @save="save" @preview="preview(target)"
                       @remove="open({ kind: 'remove', title: '删除配置' })" />
      <div v-if="machine.problem" class="system-alert">
        <CircleAlert :size="16" /><span>{{ machine.problem }}</span>
        <button class="link" :disabled="!!busy || refreshing" @click="refresh">{{ refreshing ? '读取中…' : '重试' }}</button>
      </div>
      <HostEditor :key="current.id" v-model="content" v-model:size="prefs.size" v-model:font="prefs.font" v-model:wrap="prefs.wrap"
                  :line-height="prefs.lineHeight" :numbers="prefs.numbers" :fonts="fonts" :locked="!!busy"
                  @cursor="(line, column) => cursor = { line, column }" />
      <div v-if="notice" class="notice" :class="{ error: notice.error }" role="status">
        <CircleAlert v-if="notice.error" :size="18" /><CircleCheck v-else :size="18" />
        <span>{{ notice.text }}</span>
        <button class="icon-btn" title="关闭提示" aria-label="关闭提示" @click="notice = undefined"><X /></button>
      </div>
      <footer class="statusbar">
        <div class="status">
          <span class="dot" :class="{ muted: !machine.active }" />
          <span class="ellipsis" :title="activeName">{{ machine.active ? '当前生效 · ' : '' }}{{ activeName }}</span>
          <span v-if="machine.changed" class="changed" title="系统中的内容与已保存配置不一致">内容有差异</span>
          <button class="icon-btn refresh" :disabled="!!busy || refreshing" title="刷新系统状态" aria-label="刷新系统状态" @click="refresh">
            <RefreshCw :class="{ spin: refreshing || busy === 'order' }" />
          </button>
          <button v-if="machine.active" class="stop" :disabled="!!busy" @click="preview('')"><LoaderCircle v-if="busy === 'disable'" class="spin" /><Power v-else />全部停用</button>
        </div>
        <div class="cursor"><span class="encoding">UTF-8</span><span>第 {{ cursor.line }} 行，第 {{ cursor.column }} 列</span></div>
      </footer>
    </main>
  </div>

  <Modal v-if="panel" :key="panel.kind" :title="panel.title" :locked="!!busy || settingBusy" :error="modalError"
         :wide="panel.kind === 'history' || panel.kind === 'preview'" @close="open()">
    <ProfileForm v-if="panel.kind === 'form'" :seed="panel.seed" :profiles="profiles" :locked="!!busy" @submit="saveProfile" />
    <Preferences v-else-if="panel.kind === 'settings'" :model-value="prefs" @busy="settingBusy = $event" />
    <template v-else-if="panel.kind === 'import'">
      <p class="hint">导入会创建独立的本地副本，不会立即更改系统文件。</p>
      <button v-for="source in sources" :key="source.name" class="import-option" :disabled="!!busy" @click="importFile(source.system)">
        <LoaderCircle v-if="busy === source.action" class="spin" /><component :is="source.icon" v-else />
        <span><strong>{{ source.name }}</strong><small>{{ source.description }}</small></span><ChevronRight :size="16" />
      </button>
    </template>
    <template v-else-if="panel.kind === 'history'">
      <p class="hint">每次切换前会备份完整系统文件。恢复仅替换 HostsDock 管理的部分。</p>
      <div v-if="busy === 'history'" class="empty"><LoaderCircle class="spin" />正在读取备份…</div>
      <div v-else-if="!backups.length" class="empty">
        <button v-if="modalError" class="btn" @click="history">重新读取</button>
        <template v-else><History :size="32" />暂无备份，首次应用配置后会出现在这里</template>
      </div>
      <div v-for="item in backups" :key="item.file" class="backup-row">
        <History :size="18" /><span>{{ item.date }}</span><span class="hint">{{ (item.size / 1024).toFixed(1) }} KB</span>
        <button class="btn" :disabled="!!busy" @click="preview('', item.file)"><LoaderCircle v-if="busy === 'restore'" class="spin" />预览恢复</button>
      </div>
    </template>
    <RuleDiff v-else-if="panel.kind === 'preview'" :data="panel.data" :restoring="panel.restoring"
              :name="previewName" />
    <p v-else-if="panel.kind === 'remove'">确定删除「{{ current?.name }}」吗？这份本地配置及未保存的编辑将一并移除。</p>
    <p v-else-if="panel.kind === 'exit'">共有 {{ dirty.length }} 份配置尚未保存。退出前是否保存到本地？</p>

    <template v-if="panel.kind !== 'import' && panel.kind !== 'history' && panel.kind !== 'settings'" #footer>
      <button class="btn" :disabled="!!busy" @click="open()">取消</button>
      <button v-if="panel.kind === 'form'" type="submit" form="profile-form" class="btn primary" :disabled="!!busy">
        <LoaderCircle v-if="busy" class="spin" />保存
      </button>
      <button v-else-if="panel.kind === 'preview'" class="btn primary" :disabled="!!busy" @click="apply(panel.data.token)">
        <LoaderCircle v-if="busy" class="spin" /><ShieldCheck v-else />{{ busy ? '写入中…' : panel.restoring ? '确认恢复' : panel.data.target ? '确认应用' : '确认停用' }}
      </button>
      <button v-else-if="panel.kind === 'remove'" class="btn destructive" :disabled="!!busy" @click="remove"><LoaderCircle v-if="busy" class="spin" />确认删除</button>
      <template v-else-if="panel.kind === 'exit'">
        <button class="btn" :disabled="!!busy" @click="close(false)"><LoaderCircle v-if="busy === 'exit'" class="spin" />放弃修改</button>
        <button class="btn primary" :disabled="!!busy" @click="close(true)"><LoaderCircle v-if="busy === 'save-all'" class="spin" />保存并退出</button>
      </template>
    </template>
  </Modal>
</template>

<script setup lang="ts">
import { computed, shallowRef } from 'vue'
import { ChevronRight, CircleAlert, CircleCheck, FileText, History, LoaderCircle, Monitor, Power, RefreshCw, ShieldCheck, X } from '@lucide/vue'
import { useWorkspace } from './useWorkspace'
import HostEditor from './components/HostEditor.vue'
import ProfileSidebar from './components/ProfileSidebar.vue'
import WorkspaceHeader from './components/WorkspaceHeader.vue'
import Modal from './components/Modal.vue'
import Preferences from './components/Preferences.vue'
import ProfileForm from './components/ProfileForm.vue'
import RuleDiff from './components/RuleDiff.vue'

const {
  activeName, apply, backups, busy, close, content, current, dirty, edit, exportFile, fonts, history,
  importFile, load, loadingError, machine, modalError, notice, open, panel, prefs, preview, profiles,
  refresh, refreshing, remove, reorder, save, saveProfile, select, selected, target, unsavedTarget, version,
} = useWorkspace()
const cursor = shallowRef({ line: 1, column: 1 })
const settingBusy = shallowRef(false)
const sources = [
  { name: '从文件导入', description: '支持纯文本和 hosts 文件', icon: FileText, system: false, action: 'file' },
  { name: '从系统导入', description: '读取原有内容，跳过本软件写入的规则', icon: Monitor, system: true, action: 'system' },
]
const previewName = computed(() => {
  const p = panel.value
  if (p?.kind !== 'preview') return ''
  return profiles.value.find(item => item.id === p.data.target)?.name ?? '备份配置'
})
</script>

<style scoped>
.loading-screen, .empty { display: flex; flex-direction: column; align-items: center; justify-content: center; gap: .8rem; padding: 2rem; text-align: center; color: var(--secondary); }
.loading-screen { height: 100%; }
.loading-screen h1 { font-size: 1.3rem; }
.app-layout { display: grid; grid-template-columns: clamp(14.5rem, 22vw, 19rem) minmax(0, 1fr); height: 100%; grid-template-rows: minmax(0, 1fr); }
main { display: flex; flex-direction: column; position: relative; container: content / inline-size; }
.statusbar, .status, .cursor, .stop, .notice, .import-option, .backup-row, .system-alert { display: flex; align-items: center; }
.statusbar { justify-content: space-between; padding: 0 1.15rem; gap: .75rem; border-top: 1px solid var(--border); min-height: 2.65rem; flex-shrink: 0; color: var(--secondary); font-size: .8rem; }
.status { gap: .54rem; min-width: 0; }
.dot.muted { background: var(--soft); }
.changed { color: var(--amber); white-space: nowrap; }
.cursor { gap: 1.3rem; white-space: nowrap; font-variant-numeric: tabular-nums; }
.encoding { color: var(--soft); font-family: var(--mono); }
.stop { flex-shrink: 0; gap: .3rem; color: var(--secondary); padding: .32rem .46rem; border-radius: .4rem; }
.stop:hover { color: var(--bad); background: var(--bad-bg); }
.refresh { width: 1.64rem; height: 1.64rem; }
.stop svg, .refresh svg { width: 14px; height: 14px; }
.system-alert { padding: .58rem 1rem; gap: .5rem; background: var(--bad-bg); color: var(--bad); font-size: .84rem; overflow-wrap: anywhere; }
.system-alert button { margin-left: auto; flex-shrink: 0; }
.notice { position: absolute; gap: .58rem; left: 50%; bottom: 3.5rem; transform: translateX(-50%); z-index: 6; min-width: max-content; max-width: 92%; padding: .54rem .72rem .54rem .92rem; background: var(--surface); border: 1px solid var(--border); border-radius: .6rem; box-shadow: 0 4px 18px #0d1b3a1f; color: var(--good); font-size: .86rem; }
.notice span { max-width: 60cqw; overflow-wrap: anywhere; color: var(--text); white-space: pre-line; user-select: text; }
.notice.error { color: var(--bad); border-color: var(--bad); }
.notice button { width: 1.55rem; height: 1.55rem; }
.import-option { padding: .9rem 1rem; border-radius: .65rem; width: 100%; border: 1px solid var(--border); margin-top: .88rem; gap: .95rem; text-align: left; }
.import-option:hover { border-color: var(--accent); background: var(--tint); }
.import-option svg:first-child { color: var(--accent); }
.import-option span { flex: 1; }
.import-option small { display: block; margin-top: .12rem; color: var(--secondary); font-size: .78rem; }
.backup-row { padding: .74rem 0; gap: .8rem; font-variant-numeric: tabular-nums; }
.backup-row + .backup-row { border-top: 1px solid var(--border); }
.backup-row button { margin-left: auto; }
@container content (width < 40rem) { .encoding, .changed { display: none; } .statusbar { padding-inline: .68rem; } }
@container content (width < 30rem) { .cursor { display: none; } }
@media (max-width: 960px) { .app-layout { grid-template-columns: clamp(184px, 23vw, 225px) minmax(0, 1fr); } }
</style>

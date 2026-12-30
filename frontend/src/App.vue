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
    <ProfileSidebar :profiles="profiles" :selected="selected" :dirty="dirty" :active="machine.active" :busy="busy" :version="version" :new-version="updates.release?.version"
                    @create="edit('new')" @rename="edit('rename', $event)" @remove="confirmRemoval" @select="select" @reorder="reorder"
                    @import="importFile" @snapshots="open({ kind: 'snapshots', page: $event, title: '当前 hosts 与备份' })"
                    @settings="open({ kind: 'settings', title: '设置' })" />
    <main>
      <WorkspaceHeader :profile="current" :busy="busy" :dirty="dirty.includes(selected)" :unsaved-target="unsavedTarget"
                       :active="selected === 'common' ? !!machine.active : machine.active === selected"
                       :add-gap="selected === 'common' && machine.missingGap && !machine.commonChanged && !unsavedTarget"
                       :changed="selected === 'common' ? machine.commonChanged : machine.changed" :unavailable="!!machine.problem || !machine.revision"
                       @rename="edit('rename')" @copy="edit('copy')" @export="exportFile" @save="save" @preview="preview(selected)"
                       @remove="confirmRemoval(current)" />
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
          <button class="icon-btn refresh" :disabled="!!busy || refreshing" title="重新检查本机 hosts 的生效状态，不写入文件" aria-label="重新检查本机状态" @click="refresh">
            <RefreshCw :class="{ spin: refreshing || busy === 'order' }" />
          </button>
          <button v-if="machine.active" class="stop" :disabled="!!busy" @click="preview('')"><LoaderCircle v-if="busy === 'disable'" class="spin" /><Power v-else />全部停用</button>
        </div>
        <div class="cursor"><span class="encoding">UTF-8</span><span>第 {{ cursor.line }} 行，第 {{ cursor.column }} 列</span></div>
      </footer>
    </main>
  </div>

  <Modal v-if="panel" :key="panel.kind" :title="panel.title" :locked="!!busy || dialogBusy || updates.installing" :error="modalError"
         :wide="panel.kind === 'preview'" :archive="panel.kind === 'snapshots'" @close="open()">
    <ProfileForm v-if="panel.kind === 'form'" :seed="panel.seed" :profiles="profiles" :locked="!!busy" @submit="saveProfile" />
    <Preferences v-else-if="panel.kind === 'settings'" :model-value="prefs" :version="version" :updates="updates"
                 :dirty-count="dirty.length" @busy="dialogBusy = $event" />
    <SnapshotCenter v-else-if="panel.kind === 'snapshots'" :page="panel.page" :prefs="prefs" :library-revision="library.revision"
                    :applying="busy === 'apply'" @busy="dialogBusy = $event" @apply="apply" @save-as="edit('import', undefined, $event)" />
    <RuleDiff v-else-if="panel.kind === 'preview'" :data="panel.data" :name="previewName" :prefs="prefs" />
    <template v-else-if="panel.kind === 'remove'">
      <p>确定删除配置「<strong>{{ panel.profile.name }}</strong>」吗？</p>
      <p v-if="dirty.includes(panel.profile.id)" class="removal-note problem">这份配置有未保存的修改，删除后将一并丢失。</p>
      <p v-else class="removal-note hint">只删除这份本地配置，当前 hosts 和备份不受影响。</p>
    </template>
    <p v-else-if="panel.kind === 'exit'">共有 {{ dirty.length }} 份配置尚未保存。退出前是否保存到本地？</p>

    <template v-if="panel.kind !== 'snapshots' && panel.kind !== 'settings'" #footer>
      <button class="btn" :disabled="!!busy" @click="open()">取消</button>
      <button v-if="panel.kind === 'form'" type="submit" form="profile-form" class="btn primary" :disabled="!!busy">
        <LoaderCircle v-if="busy" class="spin" />保存
      </button>
      <button v-else-if="panel.kind === 'preview'" class="btn primary" :disabled="!!busy" @click="apply(panel.data.token)">
        <LoaderCircle v-if="busy" class="spin" /><ShieldCheck v-else />{{ busy ? '写入中…' : panel.data.common ? '确认更新公共规则' : panel.data.target ? '确认替换' : '确认停用并还原' }}
      </button>
      <button v-else-if="panel.kind === 'remove'" class="btn destructive" :disabled="!!busy" @click="remove">
        <LoaderCircle v-if="busy === 'remove'" class="spin" /><Trash2 v-else />
        {{ busy === 'remove' ? '删除中…' : '确认删除' }}
      </button>
      <template v-else-if="panel.kind === 'exit'">
        <button class="btn" :disabled="!!busy" @click="close(false)"><LoaderCircle v-if="busy === 'exit'" class="spin" />放弃修改</button>
        <button class="btn primary" :disabled="!!busy" @click="close(true)"><LoaderCircle v-if="busy === 'save-all'" class="spin" />保存并退出</button>
      </template>
    </template>
  </Modal>
</template>

<script setup lang="ts">
import { computed, shallowRef } from 'vue'
import { CircleAlert, CircleCheck, LoaderCircle, Power, RefreshCw, ShieldCheck, Trash2, X } from '@lucide/vue'
import { useWorkspace } from './useWorkspace'
import HostEditor from './components/HostEditor.vue'
import ProfileSidebar from './components/ProfileSidebar.vue'
import WorkspaceHeader from './components/WorkspaceHeader.vue'
import Modal from './components/Modal.vue'
import Preferences from './components/Preferences.vue'
import ProfileForm from './components/ProfileForm.vue'
import RuleDiff from './components/RuleDiff.vue'
import SnapshotCenter from './components/SnapshotCenter.vue'

const {
  activeName, apply, busy, close, confirmRemoval, content, current, dirty, edit, exportFile, fonts,
  importFile, library, load, loadingError, machine, modalError, notice, open, panel, prefs, preview, profiles,
  refresh, refreshing, remove, reorder, save, saveProfile, select, selected, unsavedTarget, updates, version,
} = useWorkspace()
const cursor = shallowRef({ line: 1, column: 1 })
const dialogBusy = shallowRef(false)
const previewName = computed(() => {
  const p = panel.value
  if (p?.kind !== 'preview') return ''
  return profiles.value.find(item => item.id === p.data.target)?.name ?? '备份配置'
})
</script>

<style scoped>
.removal-note { margin-top: .55rem; font-size: .84rem; }
.loading-screen { display: flex; flex-direction: column; align-items: center; justify-content: center; gap: .8rem; padding: 2rem; text-align: center; color: var(--secondary); height: 100%; }
.loading-screen h1 { font-size: 1.3rem; }
.app-layout { display: grid; grid-template-columns: clamp(14.5rem, 22vw, 19rem) minmax(0, 1fr); height: 100%; grid-template-rows: minmax(0, 1fr); }
main { display: flex; flex-direction: column; position: relative; container: content / inline-size; }
.statusbar, .status, .cursor, .stop, .notice, .system-alert { display: flex; align-items: center; }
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
@container content (width < 40rem) { .encoding, .changed { display: none; } .statusbar { padding-inline: .68rem; } }
@container content (width < 30rem) { .cursor { display: none; } }
@media (max-width: 960px) { .app-layout { grid-template-columns: clamp(184px, 23vw, 225px) minmax(0, 1fr); } }
</style>

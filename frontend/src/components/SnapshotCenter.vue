<template>
  <section class="archive" :aria-busy="locked">
    <template v-if="confirmation && selected">
      <div class="restore-heading">
        <button type="button" class="link back" :disabled="locked" @click="confirmation = undefined"><ArrowLeft :size="16" />返回备份</button>
        <strong class="ellipsis" :title="selected.label">{{ selected.label || (selected.manual ? '手动备份' : '自动备份') }}</strong>
        <time>{{ selected.date }}</time>
      </div>
      <div class="restore-view">
        <RuleDiff :data="confirmation" :scope="scope" :prefs="prefs" />
      </div>
      <div class="restore-footer">
        <button class="btn" :disabled="locked" @click="confirmation = undefined">返回查看</button>
        <button class="btn" :class="scope === 'full' ? 'destructive' : 'primary'" :disabled="locked" @click="emit('apply', confirmation.token)">
          <LoaderCircle v-if="applying" class="spin" /><ShieldCheck v-else />
          {{ applying ? '恢复中…' : scope === 'full' ? '确认恢复整份文件' : '确认恢复软件规则' }}
        </button>
      </div>
    </template>

    <template v-else>
      <form class="bar" @submit.prevent="readFiles('backup')">
        <strong>备份当前 hosts</strong>
        <input v-model="label" type="text" class="input" placeholder="备份备注（选填）" aria-label="备份备注" maxlength="24" :disabled="locked" />
        <button class="btn primary" type="submit" :disabled="locked">
          <LoaderCircle v-if="pending === 'backup'" class="spin" /><Archive v-else />
          {{ pending === 'backup' ? '备份中…' : '立即备份' }}
        </button>
        <button type="button" class="btn refresh" :disabled="locked" title="从磁盘重新读取所选文件和备份列表" @click="readFiles('reload', active)">
          <RefreshCw :class="{ spin: pending === 'reload' || pending === 'initial' }" />重新读取
        </button>
      </form>
      <div v-if="!deletion && (error || success)" role="status" class="notice" :class="{ failure: error }">
        <CircleAlert v-if="error" :size="16" /><CircleCheck v-else :size="16" />
        <span>{{ error || success }}</span>
      </div>
      <div class="files">
        <aside>
          <button class="current" :aria-pressed="!active" :disabled="locked" @click="readFiles('select', '')">
            <LoaderCircle v-if="pending === 'select' && !active" class="spin" :size="17" /><FileText v-else :size="17" />当前 hosts
          </button>
          <h3>备份记录<span>{{ records.length }}</span></h3>
          <div class="history">
            <div v-if="!records.length" class="empty-list">
              <template v-if="pending">正在读取…</template>
              <template v-else-if="listError">列表读取失败，请重新读取。</template>
              <template v-else>还没有备份。点击上方“立即备份”即可保存第一份。</template>
            </div>
            <div v-for="item in records" :key="item.file" class="record">
              <button class="pick" :disabled="locked" :aria-pressed="active === item.file"
                      :title="(item.label || item.date) + ' · ' + formatBytes(item.size)" @click="readFiles('select', item.file)">
                <span class="row-label">
                  <LoaderCircle v-if="pending === 'select' && active === item.file" class="spin" :size="14" />
                  <span class="kind" :class="{ manual: item.manual }">{{ item.manual ? '手动' : '自动' }}</span>
                  <span class="ellipsis">{{ item.label || formatBytes(item.size) }}</span>
                </span>
                <time>{{ item.date }}</time>
              </button>
              <button class="icon-btn trash" :disabled="locked" title="删除这份备份"
                      :aria-label="'删除备份 ' + item.date + ' ' + item.label" @click="confirmDelete(item)">
                <LoaderCircle v-if="pending === 'confirmDelete' && active === item.file" class="spin" /><Trash2 v-else />
              </button>
            </div>
          </div>
        </aside>
        <div class="document">
          <div v-if="!snapshot" class="empty-view">
            <template v-if="pending"><LoaderCircle class="spin" :size="24" />正在读取文件…</template>
            <template v-else>
              <CircleAlert :size="24" />文件内容无法显示
              <button class="btn" @click="readFiles('reload', active)">重新读取</button>
            </template>
          </div>
          <template v-else>
            <div class="document-head">
              <div class="title">
                <div class="row-label">
                  <strong class="ellipsis" :title="selected?.label">{{ selected ? selected.label || '备份原文' : '当前系统文件' }}</strong>
                  <span class="kind">只读</span>
                </div>
                <span class="detail ellipsis" :title="selected ? selected.date : snapshot.path">
                  {{ selected ? selected.date : snapshot.path }}
                </span>
              </div>
              <button class="icon-btn" title="查找内容  Ctrl + F" aria-label="查找内容" :disabled="locked || !snapshot.content" @click="editor?.searchText()"><Search /></button>
              <button class="btn save" :disabled="locked || !snapshot.content" title="保留所有映射并移除软件标记，不修改系统文件" @click="saveAs">
                <LoaderCircle v-if="pending === 'copy'" class="spin" /><CopyPlus v-else />另存为配置
              </button>
            </div>
            <HostEditor v-if="snapshot.content" :key="active + snapshot.revision" ref="editor" read-only locked
                        :model-value="snapshot.content" :font="prefs.font" :size="prefs.size" :line-height="prefs.lineHeight"
                        :numbers="prefs.numbers" :wrap="prefs.wrap" :fonts="[]" />
            <div v-else class="empty-view">这份文件是空的</div>
            <div class="document-footer">
              <span class="meta ellipsis" :title="snapshot.format + ' · ' + formatBytes(snapshot.size)">{{ snapshot.format }} · {{ formatBytes(snapshot.size) }}</span>
              <template v-if="selected">
                <label class="scope">恢复范围
                  <select v-model="scope" class="input" :disabled="locked" aria-label="恢复范围">
                    <option value="full">整份文件</option>
                    <option value="managed">仅软件规则</option>
                  </select>
                </label>
                <button class="btn primary" :disabled="locked" @click="previewRestore">
                  <LoaderCircle v-if="pending === 'preview'" class="spin" /><Eye v-else />预览恢复
                </button>
              </template>
              <span v-else class="hint ellipsis">仅在本机读取，不会更改文件</span>
            </div>
          </template>
        </div>
      </div>
      <Modal v-if="deletion" title="删除备份" :locked="locked" :error="error" @close="deletion = undefined">
        <p>确定永久删除这份{{ deletion.manual ? '手动' : '自动' }}备份吗？</p>
        <div class="delete-info">
          <strong v-if="deletion.label">{{ deletion.label }}</strong>
          <span>{{ deletion.date }} · {{ formatBytes(deletion.size) }}</span>
        </div>
        <p class="hint">删除后无法撤销。当前 hosts、已保存的配置和其他备份均不受影响。</p>
        <template #footer>
          <button class="btn" :disabled="locked" @click="deletion = undefined">取消</button>
          <button class="btn destructive" :disabled="locked" @click="deleteBackup">
            <LoaderCircle v-if="pending === 'delete'" class="spin" /><Trash2 v-else />
            {{ pending === 'delete' ? '删除中…' : '确认删除' }}
          </button>
        </template>
      </Modal>
    </template>
  </section>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, shallowRef, useTemplateRef } from 'vue'
import { Archive, ArrowLeft, CircleAlert, CircleCheck, CopyPlus, Eye, FileText, LoaderCircle, RefreshCw, Search, ShieldCheck, Trash2 } from '@lucide/vue'
import { call, type Backup, type Preview, type Profile, type RestoreRequest, type Snapshot } from '../desktop'
import type { Preferences } from '../usePreferences'
import HostEditor from './HostEditor.vue'
import Modal from './Modal.vue'
import RuleDiff from './RuleDiff.vue'

const props = defineProps<{ page: 'current' | 'history', prefs: Preferences, libraryRevision: string, applying: boolean }>()
const emit = defineEmits<{ busy: [state: boolean], apply: [token: string], 'save-as': [item: Pick<Profile, 'name' | 'content'>] }>()
const editor = useTemplateRef('editor')
const records = shallowRef<Backup[]>([])
const active = shallowRef('')
const selected = computed(() => records.value.find(item => item.file === active.value))
const snapshot = shallowRef<Snapshot>()
const confirmation = shallowRef<Preview>()
const deletion = shallowRef<Backup & { revision: string }>()
const scope = shallowRef<RestoreRequest['scope']>('full')
const label = shallowRef('')
const pending = shallowRef('')
const locked = computed(() => !!pending.value || props.applying)
const error = shallowRef('')
const listError = shallowRef(false)
const success = shallowRef('')
let alive = true

function formatBytes(bytes: number) {
  if (bytes < 1024) return bytes + ' B'
  if (bytes < 1024 ** 2) return (bytes / 1024).toFixed(1) + ' KB'
  return (bytes / 1024 ** 2).toFixed(2) + ' MB'
}

// 读取、删除与恢复共用选择状态，任务结束前禁止重复提交和切换文件。
async function run(kind: string, task: () => Promise<void>) {
  if (!alive || locked.value) return
  pending.value = kind
  emit('busy', true)
  error.value = ''
  success.value = ''
  try { await task() }
  catch (e) {
    if (alive) error.value = success.value + (e instanceof Error ? e.message : String(e))
  } finally {
    if (alive) {
      pending.value = ''
      emit('busy', false)
    }
  }
}

async function showFile(file: string) {
  active.value = file
  snapshot.value = undefined
  const result = await call('ReadSnapshot', file)
  if (alive) snapshot.value = result
}

async function reloadFiles(file: string, index?: number) {
  snapshot.value = undefined
  // 备份目录不可用时仍允许读取系统原文，避免把查看和恢复绑定在一起。
  try {
    const items = await call('Backups')
    if (!alive) return
    records.value = items
    listError.value = false
    if (index !== undefined) file = items[Math.min(index, items.length - 1)]?.file ?? ''
    if (file && !items.some(item => item.file === file)) {
      file = ''
      error.value = '所选备份已不存在，已切回当前系统文件。'
    }
  } catch (e) {
    if (!alive) return
    records.value = []
    listError.value = true
    error.value = success.value + '无法读取备份列表：' + (e instanceof Error ? e.message : String(e))
    file = ''
  }
  await showFile(file)
}

function readFiles(kind: 'initial' | 'reload' | 'select' | 'backup', file = '') {
  return run(kind, async () => {
    if (kind === 'select') return showFile(file)
    if (kind === 'backup') {
      file = await call('BackupCurrent', label.value.trim())
      if (!alive) return
      label.value = ''
      success.value = '已新增一份手动备份，之前的备份均已保留。'
    }
    await reloadFiles(file, kind === 'initial' && props.page === 'history' ? 0 : undefined)
  })
}

function confirmDelete(item: Backup) {
  return run('confirmDelete', async () => {
    // 正在查看的备份以屏幕上的版本为准，不能悄悄换成磁盘上的新内容。
    if (active.value !== item.file || !snapshot.value) await showFile(item.file)
    if (!alive || !snapshot.value) return
    deletion.value = { ...item, size: snapshot.value.size, revision: snapshot.value.revision }
  })
}

function deleteBackup() {
  const target = deletion.value
  if (!target) return
  return run('delete', async () => {
    await call('DeleteBackup', target.file, target.revision)
    if (!alive) return
    deletion.value = undefined
    success.value = '已删除这份备份，当前 hosts 未更改。'
    // 保持列表位置，删掉最后一份后展示当前系统文件。
    await reloadFiles('', records.value.findIndex(item => item.file === target.file))
  })
}

function saveAs() {
  const source = snapshot.value
  if (!source) return
  return run('copy', async () => {
    const item = await call('SnapshotProfile', active.value, source.revision)
    if (alive) emit('save-as', { ...item, name: selected.value?.label || item.name })
  })
}

function previewRestore() {
  const source = snapshot.value
  if (!source || !selected.value) return
  const request = { file: active.value, revision: source.revision, scope: scope.value }
  return run('preview', async () => {
    const system = await call('Inspect')
    if (!alive) return
    if (system.problem) throw new Error(system.problem)
    const result = await call('Preview', '', request, system.revision, props.libraryRevision)
    if (alive) confirmation.value = result
  })
}

onMounted(() => readFiles('initial'))
onBeforeUnmount(() => {
  alive = false
  if (pending.value) emit('busy', false)
})
</script>

<style scoped>
.archive { display: flex; flex-direction: column; height: min(43rem, calc(92vh - 4rem)); min-height: 320px; container: archive / inline-size; }
.bar, .notice, .document-head, .document-footer, .restore-heading, .restore-footer, .row-label, .back, .current, h3, .scope {
  display: flex; align-items: center; gap: .58rem;
}
.bar, .document-head, .restore-heading { border-bottom: 1px solid var(--border); }
.bar, .restore-heading, .restore-footer { padding: .74rem 1.2rem; }
.bar { background: var(--sidebar); }
.bar strong, .restore-heading strong { font-size: .88rem; }
.bar input { width: min(16rem, 28%); }
.refresh { margin-left: auto; }
.notice { padding: .38rem 1.16rem; background: var(--good-bg); color: var(--good); font-size: .82rem; overflow-wrap: anywhere; }
.failure { background: var(--bad-bg); color: var(--bad); user-select: text; }
.files { display: grid; grid-template-columns: clamp(196px, 24%, 17rem) minmax(0, 1fr); grid-template-rows: minmax(0, 1fr); flex: 1; min-height: 0; }
aside, .document { display: flex; flex-direction: column; min-height: 0; min-width: 0; }
aside { border-right: 1px solid var(--border); background: var(--sidebar); padding: .76rem .58rem .5rem; }
.current, .pick { width: 100%; text-align: left; padding: .58rem .72rem; border-radius: .55rem; }
.current { font-weight: 580; }
.current:hover, .record:hover .pick[aria-pressed=false] { background: var(--hover); }
aside button[aria-pressed=true] { background: var(--selected); color: var(--accent); box-shadow: inset 3px 0 var(--accent); }
h3 { font-size: .76rem; font-weight: 560; color: var(--secondary); margin: .68rem .55rem .38rem; border-top: 1px solid var(--border); padding-top: .58rem; }
h3 span { margin-left: auto; font-family: var(--mono); }
.history { flex: 1; overflow-y: auto; min-height: 0; }
.record { position: relative; margin-bottom: .22rem; font-size: .81rem; }
.record .row-label { padding-right: 1.75rem; min-height: 1.35rem; }
.trash { position: absolute; top: .37rem; right: .36rem; width: 1.75rem; height: 1.75rem; color: var(--secondary); }
.trash svg { width: .93rem; height: .93rem; }
.trash:enabled:hover, .trash:focus-visible { color: var(--bad); background: var(--bad-bg); }
.delete-info { display: grid; gap: .16rem; margin: .7rem 0; padding: .65rem .8rem; background: var(--sidebar); border-radius: .52rem; overflow-wrap: anywhere; }
.delete-info span { color: var(--secondary); font-size: .84rem; }
.row-label { gap: .4rem; }
.kind { font-size: .7rem; padding: .05rem .38rem; border-radius: .3rem; color: var(--secondary); background: var(--hover); white-space: nowrap; }
.kind.manual { background: var(--good-bg); color: var(--good); }
time, .detail, .meta, .scope, .hint { font-size: .78rem; color: var(--secondary); }
time { display: block; font-variant-numeric: tabular-nums; white-space: nowrap; }
.record time { margin-top: .24rem; font-size: min(.77rem, 14px); }
.pick[aria-pressed=true] time { color: var(--accent); }
.empty-list { font-size: .81rem; margin: .5rem; line-height: 1.7; color: var(--soft); }
.empty-view { flex: 1; display: flex; flex-direction: column; align-items: center; justify-content: center; gap: .74rem; color: var(--secondary); }
.document-head, .document-footer { padding: .65rem 1rem; flex-shrink: 0; }
.title, .meta { min-width: 0; margin-right: auto; }
.detail { display: block; margin-top: .08rem; user-select: text; }
.document :deep(.editor-area) { min-width: 0; }
.document-footer, .restore-footer { border-top: 1px solid var(--border); }
.document-footer { justify-content: flex-end; min-height: 3.4rem; }
.scope { gap: .36rem; white-space: nowrap; }
.scope select { cursor: pointer; font-size: .83rem; color: var(--text); height: 2.22rem; padding-inline: .5rem; }
.restore-heading { gap: .95rem; }
.back { flex-shrink: 0; font-size: .86rem; }
.restore-view { flex: 1; min-height: 0; overflow: auto; padding: 1rem 1.25rem; }
.restore-footer { justify-content: flex-end; }
@container archive (width < 55rem) {
  .bar, .document-head, .document-footer, .restore-heading, .restore-footer { padding: .55rem .72rem; gap: .4rem; }
  .bar input { flex: 1; min-width: 5rem; }
  .bar strong { font-size: .8rem; }
  .meta:has(+ .scope) { display: none; }
  :where(.bar, .document, .restore-footer) .btn { font-size: .8rem; padding-inline: .55rem; }
  aside { padding-inline: .36rem; }
  .pick { padding-inline: .54rem; }
  .save svg { display: none; }
}
@container archive (width < 39rem) {
  .bar strong { display: none; }
  .files { grid-template-columns: 168px minmax(0, 1fr); }
  .record time { font-size: 12px; }
  .scope { font-size: 0; }
  .document-footer > .hint { display: none; }
}
</style>

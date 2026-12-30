<template>
  <p class="description caution" v-if="scope === 'full'">整份恢复会用备份替换当前 hosts，其他程序和你后来修改的行也会一同回退。请先核对下方内容。</p>
  <p class="description" v-else-if="scope === 'managed'">只恢复 HostsDock 管理的规则，保留系统中其他内容。下方展示恢复后的完整文件。</p>
  <p class="description" v-else-if="data.target">即将启用 <strong>{{ name }}</strong>。下方显示包含公共规则的最终改动。</p>
  <p class="description" v-else>将移除公共规则与当前环境的映射。本地配置仍可继续使用。</p>
  <div v-if="scope" class="views">
    <button v-for="tab in tabs" :key="tab.value" :aria-pressed="mode === tab.value" @click="mode = tab.value">{{ tab.label }}</button>
    <button v-if="mode !== 'diff' && fullText" class="icon-btn" title="查找内容" aria-label="查找内容" @click="editor?.searchText()"><Search /></button>
  </div>
  <div v-if="scope" class="format">当前 {{ data.beforeFormat }}　→　恢复后 {{ data.afterFormat }}</div>
  <template v-if="scope && prefs && mode !== 'diff'">
    <div class="full">
      <HostEditor v-if="fullText" :key="mode" ref="editor" read-only locked :model-value="fullText" :font="prefs.font"
                  :size="prefs.size" :line-height="prefs.lineHeight" :numbers="prefs.numbers" :wrap="prefs.wrap" :fonts="[]" />
      <span v-else class="hint">文件内容为空</span>
    </div>
  </template>
  <template v-else>
    <div class="legend">
      <span class="plus">＋ 新增</span><span class="minus">− 移除</span>
      <span class="hint" v-if="data.before === data.after">{{ scope ? '显示的文字相同，原文件的编码或换行有差异' : '仅切换配置标记，映射相同' }}</span>
    </div>
    <div v-if="parts" class="diff" tabindex="0" aria-label="配置差异">
      <div v-for="(section, i) in parts" :key="i" :class="{ plus: section.added, minus: section.removed }" class="change">
        <span>{{ section.added ? '+' : section.removed ? '−' : '' }}</span><pre>{{ section.value.replace(/\n$/, '') || ' ' }}</pre>
      </div>
    </div>
    <div v-else-if="scope" class="diff"><p>文件较大或差异较多，请切换到“当前全文”和“恢复后全文”核对内容。</p></div>
    <div v-else class="diff">
      <p>内容较长，展示完整的切换前后规则</p>
      <pre class="minus">{{ data.before }}</pre>
      <pre class="plus">{{ data.after }}</pre>
    </div>
  </template>
  <p class="hint note"><ShieldCheck :size="16" />写入前自动备份，系统可能会请求管理员授权。</p>
</template>

<script setup lang="ts">
import { computed, shallowRef, useTemplateRef } from 'vue'
import { Search, ShieldCheck } from '@lucide/vue'
import { diffLines } from 'diff'
import type { Preview, RestoreRequest } from '../desktop'
import type { Preferences } from '../usePreferences'
import HostEditor from './HostEditor.vue'
const props = defineProps<{ data: Preview, name?: string, scope?: RestoreRequest['scope'], prefs?: Preferences }>()
const editor = useTemplateRef('editor')
const tabs = [
  { value: 'diff', label: '变更对比' }, { value: 'after', label: '恢复后全文' }, { value: 'before', label: '当前全文' },
] as const
const large = props.data.before.length + props.data.after.length > 1024 * 1024
const mode = shallowRef<typeof tabs[number]['value']>(props.scope && large ? 'after' : 'diff')
const fullText = computed(() => mode.value === 'after' ? props.data.after : props.data.before)
const parts = computed(() => {
  // 限制大文件差异计算的耗时，超限仍可查看完整原文。
  const { before, after } = props.data
  if (large) return undefined
  if (props.scope) return diffLines(before, after, { timeout: 120, maxEditLength: 1200 })
  return diffLines(before ? before + '\n' : '', after ? after + '\n' : '', { timeout: 120, maxEditLength: 1200 })
})
</script>

<style scoped>
.description { margin-bottom: .85rem; }
.caution { padding: .65rem .8rem; background: var(--bad-bg); color: var(--bad); border-radius: .5rem; }
.views { display: flex; align-items: center; gap: .4rem; border-bottom: 1px solid var(--border); }
.views button { font-size: .88rem; padding: .4rem .7rem; color: var(--secondary); }
.views button[aria-pressed=true] { font-weight: 600; color: var(--accent); box-shadow: inset 0 -2px var(--accent); }
.views .icon-btn { margin-left: auto; padding-inline: 0; }
.format { margin: .55rem 0; color: var(--secondary); font: .79rem/1.5 var(--mono); }
.full { display: flex; height: min(35vh, 22rem); border: 1px solid var(--border); border-radius: .58rem; overflow: hidden; margin-bottom: .7rem; }
.full .hint { margin: auto; }
.full :deep(.editor-area) { min-width: 0; }
.legend, .note { display: flex; align-items: center; gap: .6rem; font-size: .82rem; }
.legend span { padding: .06rem .42rem; border-radius: .32rem; }
.plus { color: var(--good); background: var(--good-bg); }
.minus { color: var(--bad); background: var(--bad-bg); }
.diff { border: 1px solid var(--border); border-radius: .58rem; overflow: auto; max-height: 39vh; margin: .68rem 0 .88rem; background: var(--sidebar); user-select: text; }
.change { display: flex; padding: .24rem .75rem; gap: .5rem; }
.change span { flex: 0 0 .9rem; }
pre { white-space: pre-wrap; margin: 0; word-break: break-word; font: .88rem/1.64 var(--mono); }
.diff > pre, .diff > p { padding: .5rem .85rem; }
.views ~ .diff { max-height: min(32vh, 20rem); }
</style>

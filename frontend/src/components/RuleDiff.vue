<template>
  <p class="description caution" v-if="scope === 'full'">整份恢复会用备份替换当前 hosts，其他程序和你后来修改的行也会一同回退。请先核对下方内容。</p>
  <p class="description" v-else-if="scope === 'managed' && data.target">只恢复备份中由软件管理的规则，保留标记外的其他内容。请核对恢复后的完整文件。</p>
  <p class="description" v-else-if="spacingOnly">在公共规则与「{{ name }}」之间补一行空白，所有映射保持不变。</p>
  <p class="description" v-else-if="data.common">
    <template v-if="!data.target">移除公共规则，恢复启用前的系统内容。</template>
    <template v-else-if="data.target === 'common'">只更新公共规则，保留系统原有内容。</template>
    <template v-else>只更新公共规则，<strong>「{{ name }}」继续生效</strong>，环境内容保持不变。</template>
  </p>
  <p class="description replace" v-else-if="data.target">
    确认后将用<strong>公共规则和「{{ name }}」</strong>替换整份 hosts。
    未包含的原有映射将停用，点击“全部停用”可还原切换前的文件。
  </p>
  <p class="description" v-else>将停用软件管理的规则，恢复切换前的原有内容。已保存的环境配置不会删除。</p>
  <div class="views">
    <button v-for="tab in tabs" :key="tab.value" :aria-pressed="mode === tab.value" @click="mode = tab.value">{{ tab.label }}</button>
    <button v-if="mode !== 'diff' && fullText" class="icon-btn" title="查找内容" aria-label="查找内容" @click="editor?.searchText()"><Search /></button>
  </div>
  <div class="format">当前 {{ data.beforeFormat }}　→　{{ resultLabel }} {{ data.afterFormat }}</div>
  <template v-if="mode !== 'diff'">
    <div class="full">
      <HostEditor v-if="fullText" :key="mode" ref="editor" read-only locked :model-value="fullText" :font="prefs.font"
                  :size="prefs.size" :line-height="prefs.lineHeight" :numbers="prefs.numbers" :wrap="prefs.wrap" :fonts="[]" />
      <span v-else class="hint">文件内容为空</span>
    </div>
  </template>
  <template v-else>
    <div class="legend">
      <span class="plus">＋ 新增</span><span class="minus">− 移除</span>
      <span class="hint" v-if="data.before === data.after">显示的文字相同，原文件的编码或换行有差异</span>
    </div>
    <div v-if="parts" class="diff" tabindex="0" aria-label="配置差异">
      <div v-for="(section, i) in parts" :key="i" :class="{ plus: section.added, minus: section.removed }" class="change">
        <span>{{ section.added ? '+' : section.removed ? '−' : '' }}</span><pre>{{ section.value.replace(/\n$/, '') || ' ' }}</pre>
      </div>
    </div>
    <div v-else class="diff"><p>文件较大或差异较多，请切换到“当前全文”和“{{ resultLabel }}全文”核对内容。</p></div>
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
const props = defineProps<{ data: Preview, name?: string, scope?: RestoreRequest['scope'], prefs: Preferences }>()
const editor = useTemplateRef('editor')
const resultLabel = props.scope ? '恢复后' : props.data.common ? '更新后' : props.data.target ? '应用后' : '停用后'
// 单独补空行时对比完整文件，显示空行实际插入的位置。
const spacingOnly = props.data.common && props.data.common.before === props.data.common.after
const comparison = spacingOnly ? props.data : props.data.common ?? props.data
const tabs = [
  { value: 'diff', label: spacingOnly ? '空行位置' : props.data.common ? '公共规则对比' : '变更对比' },
  { value: 'after', label: resultLabel + '全文' }, { value: 'before', label: '当前全文' },
] as const
const large = comparison.before.length + comparison.after.length > 1024 * 1024
const mode = shallowRef<typeof tabs[number]['value']>(large ? 'after' : 'diff')
const fullText = computed(() => mode.value === 'after' ? props.data.after : props.data.before)
const parts = computed(() => {
  // 限制大文件差异计算的耗时，超限仍可查看完整原文。
  if (large) return undefined
  return diffLines(comparison.before, comparison.after, { timeout: 120, maxEditLength: 1200 })
})
</script>

<style scoped>
.description { margin-bottom: .85rem; overflow-wrap: anywhere; }
.replace { padding: .65rem .8rem; background: var(--amber-bg); color: var(--amber); border-radius: .5rem; }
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
.diff > p { padding: .5rem .85rem; }
.views ~ .diff { max-height: min(32vh, 20rem); }
</style>

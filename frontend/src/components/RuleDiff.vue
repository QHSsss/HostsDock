<template>
  <p class="description" v-if="restoring">仅恢复备份里由 HostsDock 管理的规则，保留系统里其他内容和本地配置草稿。</p>
  <p class="description" v-else-if="data.target">即将启用 <strong>{{ name }}</strong>。下方显示包含公共规则的最终改动。</p>
  <p class="description" v-else>将移除公共规则与当前环境的映射。本地配置仍可继续使用。</p>
  <div class="legend">
    <span class="plus">＋ 新增</span><span class="minus">− 移除</span>
    <span class="hint" v-if="data.before === data.after">仅切换配置标记，映射相同</span>
  </div>
  <div v-if="parts" class="diff" tabindex="0" aria-label="配置差异">
    <div v-for="(section, i) in parts" :key="i" :class="{ plus: section.added, minus: section.removed }" class="change">
      <span>{{ section.added ? '+' : section.removed ? '−' : '' }}</span><pre>{{ section.value.replace(/\n$/, '') || ' ' }}</pre>
    </div>
  </div>
  <div v-else class="diff">
    <p>内容较长，展示完整的切换前后规则</p>
    <pre class="minus">{{ data.before }}</pre>
    <pre class="plus">{{ data.after }}</pre>
  </div>
  <p class="hint note"><ShieldCheck :size="16" />写入前自动备份，系统可能会请求管理员授权。</p>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { ShieldCheck } from '@lucide/vue'
import { diffLines } from 'diff'
import type { Preview } from '../desktop'
const props = defineProps<{ data: Preview, name: string, restoring: boolean }>()
const parts = computed(() => {
  // 限制大文件差异计算的耗时，超限仍可查看完整原文。
  const { before, after } = props.data
  return diffLines(before ? before + '\n' : '', after ? after + '\n' : '', { timeout: 120, maxEditLength: 1200 })
})
</script>

<style scoped>
.description { margin-bottom: .85rem; }
.legend, .note { display: flex; align-items: center; gap: .6rem; font-size: .82rem; }
.legend span { padding: .06rem .42rem; border-radius: .32rem; }
.plus { color: var(--good); background: var(--good-bg); }
.minus { color: var(--bad); background: var(--bad-bg); }
.diff { border: 1px solid var(--border); border-radius: .58rem; overflow: auto; max-height: 39vh; margin: .68rem 0 .88rem; background: var(--sidebar); user-select: text; }
.change { display: flex; padding: .24rem .75rem; gap: .5rem; }
.change span { flex: 0 0 .9rem; }
pre { white-space: pre-wrap; margin: 0; word-break: break-word; font: .88rem/1.64 var(--mono); }
.diff > pre, .diff > p { padding: .5rem .85rem; }
</style>

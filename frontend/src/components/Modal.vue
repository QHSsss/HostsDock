<template>
  <dialog ref="dialog" :class="{ wide, archive }" :aria-label="title" @cancel.prevent="cancel">
    <header>
      <h2>{{ title }}</h2>
      <button class="icon-btn" aria-label="关闭" :disabled="locked" @click="cancel"><X /></button>
    </header>
    <div class="modal-body">
      <slot />
      <p v-if="error" class="problem" role="alert">{{ error }}</p>
    </div>
    <footer v-if="$slots.footer"><slot name="footer" /></footer>
  </dialog>
</template>

<script setup lang="ts">
import { onBeforeUnmount, onMounted, useTemplateRef } from 'vue'
import { X } from '@lucide/vue'
const props = defineProps<{ title: string, wide?: boolean, archive?: boolean, locked?: boolean, error?: string }>()
const emit = defineEmits<{ close: [] }>()
const dialog = useTemplateRef('dialog')
function cancel() {
  if (!props.locked) emit('close')
}
onMounted(() => dialog.value?.showModal())
onBeforeUnmount(() => dialog.value?.close())
</script>

<style scoped>
dialog { padding: 0; border: 1px solid var(--border); box-shadow: 0 22px 70px #101a3630; width: min(28rem, 90vw); max-height: 90vh; background: var(--surface); color: var(--text); border-radius: .91rem; margin: auto; }
dialog[open] { display: flex; flex-direction: column; }
dialog.wide { width: min(46rem, 90vw); }
dialog.archive { width: min(72rem, 95vw); max-height: calc(100vh - 28px); }
/* 备份中心内还会打开确认框，紧凑布局只作用于外层弹窗自身。 */
dialog.archive > header { padding: .7rem 1.1rem; }
dialog.archive > .modal-body { padding: 0; border-top: 1px solid var(--border); }
dialog::backdrop { background: #0e1c3c53; }
header, footer { display: flex; align-items: center; gap: .6rem; flex-shrink: 0; }
header { padding: 1.18rem 1.36rem .7rem; justify-content: space-between; }
h2 { font-size: 1.14rem; font-weight: 650; }
.modal-body { padding: .4rem 1.44rem 1.32rem; overflow: auto; overflow-wrap: anywhere; line-height: 1.65; font-size: .9rem; }
footer { padding: .95rem 1.35rem; background: var(--sidebar); border-top: 1px solid var(--border); justify-content: flex-end; }
.problem { margin-top: 1rem; white-space: pre-wrap; }
</style>

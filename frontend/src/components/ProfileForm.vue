<template>
  <form id="profile-form" @submit.prevent="submit">
    <label for="profile-name">配置名称</label>
    <input ref="field" id="profile-name" v-model="name" maxlength="60" class="input" :disabled="locked" placeholder="例如：测试环境 196" autofocus required />
    <div class="label">标记颜色</div>
    <div class="swatches">
      <button v-for="(label, key) in colors" :key="key" type="button" :class="key" :title="label" :aria-label="label"
              :disabled="locked" :aria-pressed="color === key" @click="color = key">
        <Check v-if="color === key" :size="17" />
      </button>
    </div>
    <p v-if="problem" class="problem" role="alert">{{ problem }}</p>
  </form>
</template>

<script setup lang="ts">
import { nextTick, onMounted, shallowRef, useTemplateRef } from 'vue'
import { Check } from '@lucide/vue'
import { colors, type Profile } from '../desktop'
const props = defineProps<{ seed: Profile, profiles: Profile[], locked: boolean }>()
const emit = defineEmits<{ submit: [profile: Profile] }>()
const name = shallowRef(props.seed.name)
const color = shallowRef(props.seed.color)
const field = useTemplateRef('field')
const problem = shallowRef('')
onMounted(() => nextTick(() => field.value?.select()))

function submit() {
  if (props.locked) return
  const trimmed = name.value.trim()
  if (!trimmed) { problem.value = '请填写配置名称'; return }
  if (props.profiles.some(p => p.id !== props.seed.id && p.name.toLowerCase() === trimmed.toLowerCase())) {
    problem.value = '该名称已经使用，请换一个名称'
    return
  }
  problem.value = ''
  emit('submit', { ...props.seed, name: trimmed, color: color.value })
}
</script>

<style scoped>
.input { display: block; width: 100%; margin-top: .45rem; }
.label { margin: 1.1rem 0 .6rem; }
.swatches { display: flex; gap: .9rem; padding: .16rem; }
.swatches button { width: 1.63rem; height: 1.63rem; border-radius: 50%; background: currentColor; display: grid; place-items: center; }
.swatches button[aria-pressed=true] { box-shadow: 0 0 0 2px var(--surface), 0 0 0 4px currentColor; }
.swatches svg { color: white; }
.problem { margin-top: .9rem; }
</style>

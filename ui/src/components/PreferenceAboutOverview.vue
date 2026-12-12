<script setup lang="ts" generic="T extends { id: string, title: string }">
import ProList from './pro-list/index.vue'

defineProps<{
  title: string
  headingId: string
  icon: string
  resources: readonly T[]
}>()
defineSlots<{
  developer?: () => unknown
  version?: () => unknown
  'resource-actions'?: (props: { group: T }) => unknown
  policies?: () => unknown
}>()
</script>

<template>
  <ProList class="preference-about-overview">
    <header class="preference-about-identity">
      <img :src="icon" alt="" aria-hidden="true" class="preference-about-identity-icon">
      <div class="preference-about-identity-heading">
        <h1 :id="headingId">{{ title }}</h1>
        <slot name="developer" />
      </div>
      <div v-if="$slots.version" class="preference-about-identity-version">
        <slot name="version" />
      </div>
    </header>

    <div v-if="resources.length" class="preference-about-resource-grid">
      <div v-for="group in resources" :key="group.id" :aria-label="group.title" class="preference-about-resource-group" role="group">
        <h2 class="text-lg text-color-1 font-semibold">{{ group.title }}</h2>
        <div class="preference-about-resource-actions">
          <slot name="resource-actions" :group="group" />
        </div>
      </div>
    </div>

    <div v-if="$slots.policies" class="preference-about-policy-links">
      <slot name="policies" />
    </div>
  </ProList>
</template>

<style scoped>
.preference-about-identity {
  display: flex;
  flex-direction: column;
  align-items: center;
  padding: 20px 16px 28px;
  text-align: center;
}
.preference-about-identity-icon {
  width: 176px;
  height: 176px;
  object-fit: contain;
  filter: drop-shadow(0 8px 12px rgb(0 0 0 / 12%));
}
.preference-about-identity-heading { margin-top: 22px; }
.preference-about-identity-heading h1 {
  margin: 0 0 4px;
  color: var(--ant-color-text);
  font-size: clamp(22px, 4vw, 28px);
  font-weight: 650;
  line-height: 1.25;
  letter-spacing: -0.8px;
  overflow-wrap: anywhere;
}
.preference-about-identity-version {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 100%;
  margin-top: 14px;
  color: var(--ant-color-text-secondary);
  font-size: 18px;
  line-height: 1.7;
}
:deep(.preference-about-developer) {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  color: var(--ant-color-text-secondary);
  font-size: 18px;
}
.preference-about-resource-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  padding: 12px 0 20px;
}
.preference-about-resource-group {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 10px;
  min-width: 0;
  padding: 4px 12px;
  text-align: center;
}
.preference-about-resource-group + .preference-about-resource-group { border-inline-start: 1px solid var(--ant-color-border-secondary); }
.preference-about-resource-group h2 { margin: 0; }
.preference-about-resource-actions { display: flex; align-items: center; gap: 14px; }
:deep(.preference-about-brand-action) {
  display: inline-flex;
  width: 36px;
  height: 36px;
  align-items: center;
  justify-content: center;
  padding: 0;
  border-radius: 10px;
  color: var(--ant-color-text-secondary);
}
:deep(.preference-about-brand-glyph) { font-size: 23px; color: inherit; }
:deep(.preference-about-brand-action:focus-visible), :deep(.preference-about-developer:focus-visible) {
  outline: 2px solid var(--ant-color-primary) !important;
  outline-offset: 3px;
}
.preference-about-policy-links {
  display: flex;
  flex-wrap: wrap;
  justify-content: center;
  gap: 4px 12px;
  padding-top: 16px;
  border-top: 1px solid var(--ant-color-border-secondary);
}
:deep(.preference-about-policy-action) {
  display: inline-flex;
  height: auto;
  align-items: center;
  gap: 6px;
  padding: 8px 6px;
  color: var(--ant-color-text-tertiary);
  font-size: 12px;
  white-space: normal;
}
</style>

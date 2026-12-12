<script setup lang="ts">
// Sidebar presentation ported from 3d mc pet/src/pages/preference/index.vue.
// Product routing is the HUD's own; source attribution is retained in NOTICES.md.
defineProps<{
  current: string
  label: string
  items: Array<{ id: string, label: string, icon: string }>
}>()
defineEmits<{ change: [page: string] }>()
</script>

<template>
  <nav class="preference-sidebar" :aria-label="label">
    <div class="preference-tabs">
      <button
        v-for="item in items"
        :key="item.id"
        :aria-label="item.label"
        :aria-current="current === item.id ? 'page' : undefined"
        class="preference-tab"
        :title="item.label"
        type="button"
        @click="$emit('change', item.id)"
      >
        <div
          aria-hidden="true"
          class="preference-tab-icon"
          :class="item.icon"
        />
        <span class="preference-tab-label">{{ item.label }}</span>
      </button>
    </div>
  </nav>
</template>

<style scoped>
.preference-sidebar {
  background: var(--ant-color-bg-layout);
  box-sizing: border-box;
  display: flex;
  flex: 0 0 64px;
  flex-direction: column;
  height: 100%;
  overflow-x: hidden;
  overflow-y: auto;
  padding: 16px 10px 12px;
  transition:
    flex-basis 220ms cubic-bezier(0.2, 0, 0, 1),
    width 220ms cubic-bezier(0.2, 0, 0, 1);
  width: 64px;
}
.preference-tabs {
  display: flex;
  flex: 0 0 auto;
  flex-direction: column;
  gap: 7px;
  width: 100%;
}
.preference-tab {
  align-items: center;
  background: transparent;
  border: 0;
  border-radius: 5px;
  box-sizing: border-box;
  color: var(--ant-color-text);
  cursor: pointer;
  display: flex;
  flex: 0 0 40px;
  font-family: inherit;
  font-size: 13.2px;
  font-weight: 400;
  gap: 0;
  height: 40px;
  justify-content: flex-start;
  line-height: 20px;
  padding: 0 11px;
  position: relative;
  text-align: left;
  transition:
    background-color 150ms,
    color 150ms,
    gap 220ms cubic-bezier(0.2, 0, 0, 1),
    padding 220ms cubic-bezier(0.2, 0, 0, 1);
  width: 100%;
}
.preference-tab:hover {
  background: var(--ant-color-fill-tertiary);
}
.preference-tab[aria-current='page'] {
  background: var(--ant-color-fill);
}
.preference-tab[aria-current='page']::before {
  background: var(--app-primary);
  border-radius: 2px;
  content: '';
  height: 24px;
  left: 0;
  position: absolute;
  top: 50%;
  transform: translateY(-50%);
  width: 4px;
}
.preference-tab:focus-visible {
  box-shadow: inset 0 0 0 2px var(--preference-focus-color);
}
.preference-tab-icon {
  flex: 0 0 22px;
  height: 22px;
  width: 22px;
}
.preference-tab-label {
  display: block;
  max-width: 0;
  min-width: 0;
  opacity: 0;
  overflow: hidden;
  transform: translateX(-6px);
  transition:
    max-width 220ms cubic-bezier(0.2, 0, 0, 1),
    opacity 150ms,
    transform 220ms cubic-bezier(0.2, 0, 0, 1),
    visibility 0s 220ms;
  visibility: hidden;
  white-space: nowrap;
}
@media (min-width: 700px) {
  .preference-sidebar {
    flex-basis: 200px;
    width: 200px;
  }
  .preference-tab {
    gap: 12px;
    padding: 0 14px;
  }
  .preference-tab-label {
    max-width: 140px;
    opacity: 1;
    transform: translateX(0);
    transition:
      max-width 220ms cubic-bezier(0.2, 0, 0, 1),
      opacity 150ms 60ms,
      transform 220ms cubic-bezier(0.2, 0, 0, 1),
      visibility 0s;
    visibility: visible;
  }
}
</style>

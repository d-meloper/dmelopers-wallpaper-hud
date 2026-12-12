<script setup lang="ts">
import { Flex } from 'ant-design-vue'
import { computed } from 'vue'

const { title, description, vertical, plain } = defineProps<{
  title: string
  description?: string
  vertical?: boolean
  plain?: boolean
}>()

const slots = defineSlots()

const hasDescription = computed(() => {
  return description || slots.description
})
</script>

<template>
  <Flex
    :align="vertical ? void 0 : 'center'"
    :class="plain ? undefined : 'preference-panel p-4'"
    :gap="vertical ? 'middle' : 'large'"
    justify="space-between"
    :vertical="vertical"
    :wrap="vertical ? undefined : 'wrap'"
  >
    <Flex
      align="center"
      class="min-w-0 flex-1"
      :gap="slots.leading ? 12 : undefined"
    >
      <slot name="leading" />
      <Flex
        class="min-w-0"
        vertical
      >
        <div class="min-w-0 break-words text-sm font-medium">
          <slot name="title">
            {{ title }}
          </slot>
        </div>

        <div
          class="text-xs text-color-3 [overflow-wrap:anywhere] [&_a]:(text-color-3 active:text-color-primary-7 hover:text-color-primary-5)"
          :class="{ 'mt-2': hasDescription }"
        >
          <slot name="description">
            {{ description }}
          </slot>
        </div>
      </Flex>
    </Flex>

    <slot />
  </Flex>
</template>

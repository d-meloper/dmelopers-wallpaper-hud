<script setup lang="ts">
import { Flex } from 'ant-design-vue'
import OptionStack from '../option-transition/stack.vue'

withDefaults(defineProps<{ grouped?: boolean }>(), { grouped: true })
</script>

<template>
  <OptionStack v-if="grouped" class="preference-panel p-4" :gap="32">
    <slot />
  </OptionStack>
  <Flex
    v-else
    class="min-w-0"
    :gap="0"
    vertical
  >
    <slot />
  </Flex>
</template>

import { onBeforeUnmount, onMounted } from 'vue'

let owners = 0
let wasPresent = false
const scopeClass = 'dmeloper-settings-teleports'
/** Keep Ant's original body portal/layering while opting into settings styles. */
export function useSettingsTeleportScope() {
  let mounted = false
  onMounted(() => {
    if (!owners) wasPresent = document.body.classList.contains(scopeClass)
    owners++
    mounted = true
    document.body.classList.add(scopeClass)
  })
  onBeforeUnmount(() => {
    if (!mounted) return
    mounted = false
    if (!--owners && !wasPresent) document.body.classList.remove(scopeClass)
  })
}

// Mount a component the way the app runs it: with Vuetify and a fresh Pinia.
import { flushPromises, mount } from "@vue/test-utils";
import { createPinia, setActivePinia } from "pinia";
import vuetify from "../plugins/vuetify";

export function mountApp(component, options = {}) {
  const pinia = options.pinia ?? createPinia();
  setActivePinia(pinia);
  return mount(component, {
    ...options,
    global: { plugins: [vuetify, pinia], ...options.global },
  });
}

export { flushPromises };

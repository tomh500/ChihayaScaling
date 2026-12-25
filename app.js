// Published Microsoft Store route.
const storeURL = "https://apps.microsoft.com/detail/9N91D5NSW2T8?hl=zh-cn&gl=CN&ocid=pdpshare";
const store = document.querySelector("#store");
if (!storeURL.includes("PRODUCT_ID")) {
  store.href = storeURL;
  store.removeAttribute("aria-disabled");
  store.querySelector("small").textContent = "在微软商店中获取";
  store.querySelector("i").dataset.icon = "external-link";
}

const dialog = document.querySelector("dialog");
document.querySelectorAll("[data-download]").forEach(button => {
  button.onclick = () => dialog.showModal();
});
dialog.onclick = event => {
  if (event.target !== dialog) return;
  const box = dialog.getBoundingClientRect();
  if (event.clientX < box.left || event.clientX > box.right ||
      event.clientY < box.top || event.clientY > box.bottom) dialog.close();
};


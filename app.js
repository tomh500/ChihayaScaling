// Replace the placeholder with the published Store URL to unlock this route.
const storeURL = "https://apps.microsoft.com/detail/PRODUCT_ID";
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


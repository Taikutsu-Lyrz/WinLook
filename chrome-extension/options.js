const form = document.querySelector("form");
const input = document.querySelector("#key");
const status = document.querySelector("#status");

chrome.storage.local.get("pairingKey").then(({ pairingKey }) => {
  if (pairingKey) status.textContent = "Pairing key saved.";
});

form.addEventListener("submit", async event => {
  event.preventDefault();
  await chrome.storage.local.set({ pairingKey: input.value.trim() });
  input.value = "";
  status.textContent = "Key saved. Refresh any open YouTube tabs if needed.";
});

const form = document.querySelector("form");
const input = document.querySelector("#key");
const status = document.querySelector("#status");
const siteButton = document.querySelector("#bookmark-site");
let bookmarkOrigin;

chrome.tabs.query({ active: true, currentWindow: true }).then(([tab]) => {
  try {
    const url = new URL(tab?.url);
    if (url.protocol !== "https:" && url.protocol !== "http:") return;
    bookmarkOrigin = url.protocol + "//" + url.hostname + "/*";
    siteButton.disabled = false;
  } catch {}
});
siteButton.addEventListener("click", async () => {
  if (!bookmarkOrigin) return;
  try {
    const granted = await chrome.permissions.request({ origins: [bookmarkOrigin] });
    status.textContent = granted ? "Bookmarks are allowed on this site." : "Site access was not granted.";
  } catch {
    status.textContent = "Chrome could not grant access to this site.";
  }
});

async function verifyPairing(key) {
  if (!/^[a-f0-9]{64}$/.test(key ?? "")) return { message: "Paste the key from WinLook to pair this companion." };
  try {
    const response = await fetch("http://127.0.0.1:47381/v1/bookmarks", {
      method: "POST", headers: { Authorization: "Bearer " + key, "Content-Type": "application/json" },
      body: JSON.stringify({ type: "probe" }), credentials: "omit", cache: "no-store", signal: AbortSignal.timeout(2000)
    });
    if (response.status === 401) return { message: "This key doesn’t match WinLook. Copy a fresh key from its tray menu." };
    if (response.status === 503) return { message: "Enable the Chrome companion plugin in WinLook." };
    if (!response.ok) return { message: "Update WinLook before pairing this companion." };
    const { connected, enabled } = await response.json();
    return { connected, message: connected
      ? (enabled ? "Connected to WinLook. Bookmarks are ready." : "Connected to WinLook. Enable Video Bookmarks to save positions.")
      : "Update WinLook before pairing this companion." };
  } catch {
    return { message: "Open WinLook and try connecting again." };
  }
}

chrome.storage.local.get("pairingKey").then(async ({ pairingKey }) => {
  status.textContent = (await verifyPairing(pairingKey)).message;
});

form.addEventListener("submit", async event => {
  event.preventDefault();
  status.textContent = "Checking the connection…";
  const key = input.value.trim();
  const result = await verifyPairing(key);
  if (result.connected) {
    await chrome.storage.local.set({ pairingKey: key });
    input.value = "";
  }
  status.textContent = result.message;
});

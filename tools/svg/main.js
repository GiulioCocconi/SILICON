import { startEditor } from "./editor.js";

const sessionToken = new URLSearchParams(location.search).get("token") || "";

async function api(path, body) {
  const response = await fetch(path, {
    method: body === undefined ? "GET" : "POST",
    headers: { "X-Normalize-Token": sessionToken, "Content-Type": "application/json" },
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  if (!response.ok) {
    const error = await response.json();
    throw new Error(error.error || `Request failed (${response.status})`);
  }
  return response;
}

startEditor({
  async loadState() { return (await api("/api/state")).json(); },
  async importSVG(svg) { return (await api("/api/import", { svg })).json(); },
  async exportSVG(svg) { return (await api("/api/export", { svg })).blob(); },
  async exportArchive(files, overwrite) { return (await api("/api/export-all", { files, overwrite })).blob(); },
});

import { strToU8, zipSync } from "fflate";
import { optimize } from "svgo/browser";
import palette from "../resources/app/palette.json";
import { exportName, startEditor } from "../tools/svg/editor.js";
import config from "../tools/svg/svgo.config.mjs";

const SVG_NS = "http://www.w3.org/2000/svg";
const paintProperties = ["fill", "stroke"];
const forbidden = new Set([
  "script", "foreignobject", "iframe", "object", "embed",
  "animate", "animatemotion", "animatetransform", "set",
]);

function parseSVG(svg) {
  if (new Blob([svg]).size > 10 * 1024 * 1024) throw new Error("SVG exceeds the 10 MiB size limit");
  if (/<!DOCTYPE|<!ENTITY/i.test(svg)) throw new Error("DTD and entity declarations are forbidden");
  const document = new DOMParser().parseFromString(svg, "image/svg+xml");
  const root = document.documentElement;
  if (document.querySelector("parsererror") || root.namespaceURI !== SVG_NS || root.localName !== "svg") {
    throw new Error("Invalid SVG document");
  }
  return root;
}

function elements(root) {
  return [root, ...root.querySelectorAll("*")];
}

function sanitizeSVG(root) {
  let changed = false;
  for (const element of elements(root)) {
    if (forbidden.has(element.localName.toLowerCase())) {
      element.remove();
      changed = true;
      continue;
    }
    for (const attribute of Array.from(element.attributes)) {
      const name = attribute.localName.toLowerCase();
      const value = attribute.value.trim();
      if (name.startsWith("on") || name === "base" ||
          (name === "href" && !value.startsWith("#") && !/^data:image\/(png|jpeg|gif|webp);base64,/i.test(value))) {
        element.removeAttributeNode(attribute);
        changed = true;
      }
    }
  }
  return changed;
}

function serialize(root) {
  return new XMLSerializer().serializeToString(root);
}

function mappings(element) {
  return paintProperties.map(property => element.getAttribute(`data-silicon-${property}`));
}

function importSVG(svg) {
  const root = parseSVG(svg);
  const sanitized = sanitizeSVG(root);
  const guard = `data-normalize-${crypto.randomUUID()}`;
  const expected = new Map();
  for (const element of elements(root)) {
    const values = mappings(element);
    if (values.some(Boolean)) {
      const key = String(expected.size);
      expected.set(key, values);
      element.setAttribute(guard, key);
    }
  }

  const optimized = parseSVG(optimize(serialize(root), config).data);
  for (const element of elements(optimized)) {
    const key = element.getAttribute(guard);
    const values = mappings(element);
    if (key === null && !values.some(Boolean)) continue;
    const original = expected.get(key);
    if (!original || values.some((value, index) => value !== original[index])) {
      throw new Error("SVGO moved, duplicated, or changed a palette mapping");
    }
    expected.delete(key);
    element.removeAttribute(guard);
  }
  if (expected.size) throw new Error("SVGO removed a palette mapping");

  return { sanitized: sanitizeSVG(optimized) || sanitized, svg: serialize(optimized) };
}

function exportSVG(svg) {
  const root = parseSVG(svg);
  sanitizeSVG(root);
  // The shared editor has already applied the light-theme fallback colors.
  return '<?xml version="1.0" encoding="UTF-8"?>\n' + serialize(root);
}

startEditor({
  loadState: () => ({ palette, files: [], svgo: true }),
  importSVG,
  exportSVG: svg => new Blob([exportSVG(svg)], { type: "image/svg+xml" }),
  exportArchive(files, overwrite) {
    const used = new Set();
    const reserved = new Set(files.map(({ name }) => exportName(name, new Set(), true).toLowerCase()));
    const entries = {};
    for (const { name, svg } of files) {
      entries[exportName(name, used, overwrite, reserved)] = strToU8(exportSVG(svg));
    }
    return new Blob([zipSync(entries)], { type: "application/zip" });
  },
});

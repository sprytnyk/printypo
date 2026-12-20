const root = document.documentElement;
const language = document.querySelector(".language a");
const theme = document.querySelector("#theme");
const system = matchMedia("(prefers-color-scheme: dark)");
const screenshot = document.querySelector(".screenshot");

function remember(key, value) {
  try {
    localStorage.setItem("printypo-" + key, value);
  } catch {}
}

function showTheme(dark) {
  root.style.colorScheme = dark ? "dark" : "light";
  theme.setAttribute("aria-pressed", dark);
  const file = dark ? "screenshot.jpg" : "screenshot-light.jpg";
  screenshot.href = new URL(file, screenshot.href);
  screenshot.querySelector("img").src = screenshot.href;
}

let preference;
try {
  preference = localStorage.getItem("printypo-theme");
  const preferredLanguage = localStorage.getItem("printypo-lang") || navigator.language;
  if (root.lang === "en" && /^uk\b/i.test(preferredLanguage)) {
    location.replace(language.href + location.hash);
  }
} catch {}

language.addEventListener("click", () => remember("lang", language.lang));
showTheme(preference ? preference === "dark" : system.matches);
system.addEventListener("change", () => {
  if (!preference) showTheme(system.matches);
});
theme.hidden = false;
theme.addEventListener("click", () => {
  showTheme(root.style.colorScheme !== "dark");
  preference = root.style.colorScheme;
  remember("theme", preference);
});

const paper = document.querySelector(".paper");
const photo = paper.firstElementChild;
const margin = document.querySelector("#margin");
const zoom = document.querySelector("#zoom");

function layout() {
  const count = Number(document.querySelector("[name=count]:checked").value);
  paper.replaceChildren(...Array.from({ length: count }, () => photo.cloneNode(true)));
}

function updatePreview() {
  paper.style.setProperty("--mm", margin.value);
  paper.style.setProperty("--zoom", zoom.value / 100);
  document.querySelector('output[for="margin"]').value = margin.value + (root.lang === "uk" ? " мм" : " mm");
  document.querySelector('output[for="zoom"]').value = zoom.value + "%";
}

document.querySelector("fieldset").addEventListener("change", layout);
margin.addEventListener("input", updatePreview);
zoom.addEventListener("input", updatePreview);
layout();
updatePreview();
document.querySelector("figcaption").hidden = false;

async function latestRelease() {
  const key = "printypo-release";
  try {
    const saved = sessionStorage.getItem(key);
    if (saved) return JSON.parse(saved);
  } catch {}

  const response = await fetch("https://api.github.com/repos/sprytnyk/printypo/releases/latest");
  if (!response.ok) return;
  const release = await response.json();
  const version = release.tag_name.replace(/^v/, "");
  const prefix = `Printypo-${version}-`;
  const files = {};
  for (const asset of release.assets) {
    if (asset.name.startsWith(prefix)) files[asset.name.slice(prefix.length)] = asset.browser_download_url;
  }
  const result = { version, date: release.published_at, url: release.html_url, files };
  try {
    sessionStorage.setItem(key, JSON.stringify(result));
  } catch {}
  return result;
}

async function downloads() {
  const release = await latestRelease().catch(() => null);
  if (!release) return;

  const { files, version, date, url } = release;
  const uk = root.lang === "uk";
  const downloadFor = uk ? "Завантажити для" : "Download for";
  const platform = [navigator.userAgentData?.platform, navigator.platform, navigator.userAgent].join(" ");
  const linux = files["linux-x86_64.tar.gz"] || files["x86_64.tar.gz"];
  const arm = files["linux-aarch64.tar.gz"] || files["aarch64.tar.gz"];
  const windows = files["windows-x86_64.zip"];
  const mac = [
    ["macOS · Apple Silicon", files["macos-arm64.tar.gz"]],
    ["macOS · Intel", files["macos-x86_64.tar.gz"]],
  ];
  let options = [["Linux · x64", linux], ["Linux · ARM64", arm], ["Windows", windows], ...mac];
  if (!/android|iphone|ipad|ipod/i.test(platform)) {
    if (/win/i.test(platform)) options = [[`${downloadFor} Windows`, windows]];
    else if (/mac/i.test(platform)) options = mac;
    else if (/linux|x11|cros/i.test(platform)) {
      options = [[`${downloadFor} Linux`, /aarch64|arm64/i.test(platform) ? arm : linux]];
    }
  }

  const buttons = document.querySelector(".downloads");
  const template = buttons.querySelector(".download");
  for (const [label, href] of options) {
    if (!href) continue;
    const link = template.cloneNode(true);
    link.href = href;
    link.querySelector("span").textContent = label;
    buttons.append(link);
  }
  const all = document.createElement("a");
  all.href = url;
  all.textContent = uk ? "Усі завантаження" : "All downloads";
  buttons.append(all);
  template.remove();

  const when = new Date(date).toLocaleDateString(uk ? "uk-UA" : "en-GB", { dateStyle: "long" }).replace(/\.$/, "");
  document.querySelector(".platforms").textContent = uk
    ? `Версія ${version} вийшла ${when}. Printypo безкоштовна й має відкритий код за ліцензією MIT.`
    : `Version ${version} was released on ${when}. Printypo is free and open source under the MIT licence.`;
}

downloads();

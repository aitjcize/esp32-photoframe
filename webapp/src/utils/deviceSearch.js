// Finds a frame in the list of utils/deviceCatalog.js by whatever its owner
// knows about it: maker, model, kit, panel, screen size, resolution or colors.

const COLOR_WORDS = {
  color: ["color", "colour", "colored", "coloured", "6-color", "six color", "Spectra 6", "E6"],
  bwry: ["color", "colour", "4-color", "four color", "red yellow"],
  gray: ["gray", "grey", "grayscale", "greyscale", "monochrome"],
  bw: ["black white", "BW", "B&W", "monochrome"],
};

// True of every frame here, or of none in particular
const FILLER = new Set(
  "a an the and or of for with my photo picture digital frame frames display screen epaper eink".split(
    " "
  )
);

function words(text) {
  return text
    .toLowerCase()
    .normalize("NFKD")
    .replace(/\p{M}/gu, "")
    .replace(/(\d),(\d)/g, "$1.$2")
    .replace(/\be[\s-]*(paper|ink)\b/g, "e$1")
    .replace(/(\d)\s*[x×*]\s*(\d)/g, "$1x$2")
    .replace(/(\d)\s*[x×*]\s*$/, "$1")
    .replace(/\bb\s*[&/]\s*w\b/g, "bw")
    .split(/[^\p{L}\p{N}.]+/u)
    .map((word) => word.replace(/^\.+|\.+$/g, ""))
    .filter((word) => word && !FILLER.has(word));
}

/** The query as a list of words and of screen sizes, { inches: "7.3" }. */
function parse(query) {
  const terms = [];
  const size = /(?<![\p{L}\d.,])(\d+(?:[.,]\d+)?)[\s-]*(?:["”“″]|''|’’|′′|inch(?:es)?\b|in\b)/giu;
  let from = 0;
  for (const match of query.matchAll(size)) {
    terms.push(...words(query.slice(from, match.index)), { inches: match[1].replace(",", ".") });
    from = match.index + match[0].length;
  }
  return [...terms, ...words(query.slice(from))];
}

// People round: 13" finds 13.3", 4" finds 3.97"
function hasSize(sizes, inches) {
  if (inches.includes(".")) return sizes.some((size) => String(size).startsWith(inches));
  const whole = Number(inches);
  return sizes.some((size) => Math.floor(size) === whole || Math.abs(size - whole) <= 0.3);
}

function searchable({ search }) {
  const [a, b] = search.resolution;
  return [
    ...search.names,
    ...search.tones.flatMap((tone) => COLOR_WORDS[tone]),
    `${a}x${b}`,
    `${b}x${a}`,
    `${a}`,
    `${b}`,
  ].map(words);
}

// The start of a word, also of several written as one ("ee04", "esp32s3"), or
// a longer piece from its middle ("1002", "painter"). A single digit is a word
// of its own or a size in inches: the 4 of "4 color" isn't the start of 480.
function hasText(phrases, text) {
  if (/^\d$/.test(text)) {
    return phrases.some((phrase) =>
      phrase.some((word) => word === text || word.startsWith(`${text}.`))
    );
  }
  return phrases.some((phrase) =>
    phrase.some(
      (word, i) =>
        phrase.slice(i).join("").startsWith(text) || (text.length >= 4 && word.includes(text))
    )
  );
}

function matches(device, terms) {
  const phrases = searchable(device);
  // Each word counts, but a name may be split up: "EE 04", "photo painter"
  const from = (i) => {
    if (i === terms.length) return true;
    if (terms[i].inches) return hasSize(device.search.sizes, terms[i].inches) && from(i + 1);
    let text = "";
    for (let j = i; j < terms.length && !terms[j].inches; j++) {
      text += terms[j];
      if (hasText(phrases, text) && from(j + 1)) return true;
    }
    return false;
  };
  return from(0);
}

const FILTERS = {
  ready: (s) => s.readyMade,
  build: (s) => !s.readyMade,
  color: (s) => s.tones.some((tone) => tone === "color" || tone === "bwry"),
  gray: (s) => s.tones.includes("gray"),
  bw: (s) => s.tones.includes("bw"),
};

/**
 * The vendors of groupByVendor() with only the devices that match every word
 * of the query and every filter ("ready", "build", "color", "gray", "bw").
 */
export function searchVendors(vendors, query, filters = []) {
  const terms = parse(query);
  return vendors
    .map((vendor) => ({
      ...vendor,
      devices: vendor.devices.filter(
        (device) => filters.every((name) => FILTERS[name](device.search)) && matches(device, terms)
      ),
    }))
    .filter((vendor) => vendor.devices.length);
}

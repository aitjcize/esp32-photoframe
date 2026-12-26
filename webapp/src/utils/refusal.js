// Why the frame refused a request, in its own words: JSON with a message or an
// error, or a line of text. The fallback stands in for anything else.
export async function refusalReason(response, fallback = "the frame refused") {
  const text = (await response.text().catch(() => "")).trim();
  let said;
  try {
    said = JSON.parse(text);
  } catch {
    return text && !text.startsWith("<") ? text : fallback;
  }
  return said?.message || said?.error || fallback;
}

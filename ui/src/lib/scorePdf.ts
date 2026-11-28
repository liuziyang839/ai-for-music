import type { ScorePages } from "./scorePages";
import { scorePdfStream, vectorNumber } from "./scoreVector";

const PT_PER_MM = 72 / 25.4;

/** PDF contains filled/stroked outlines from the page drawing, including every text glyph. */
export function scorePagesToPdf({ pages }: ScorePages): Uint8Array {
  if (!pages.length) throw new Error("A score PDF needs at least one page");
  const pageId = (i: number) => 3 + 2 * i;
  const objects = ["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Count " + pages.length
    + " /Kids [" + pages.map((_, i) => pageId(i) + " 0 R").join(" ") + "] >>"];
  pages.forEach((page, i) => {
    const width = page.widthMm * PT_PER_MM, height = page.heightMm * PT_PER_MM;
    const stream = scorePdfStream(height, width / page.width, page.drawing);
    objects.push("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + vectorNumber(width) + " " + vectorNumber(height)
      + "] /Resources << >> /Contents " + (pageId(i) + 1) + " 0 R >>",
    "<< /Length " + stream.length + " >>\nstream\n" + stream + "endstream");
  });
  const out = ["%PDF-1.4\n"];
  const xref = ["0000000000 65535 f \n"];
  let offset = out[0].length;
  objects.forEach((object, i) => {
    xref.push(String(offset).padStart(10, "0") + " 00000 n \n");
    const record = (i + 1) + " 0 obj\n" + object + "\nendobj\n";
    out.push(record);
    offset += record.length;
  });
  out.push("xref\n0 " + xref.length + "\n", ...xref,
    "trailer\n<< /Size " + xref.length + " /Root 1 0 R >>\nstartxref\n" + offset + "\n%%EOF\n");
  return new TextEncoder().encode(out.join(""));
}

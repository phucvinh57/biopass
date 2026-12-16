import { describe, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { ModelOptionLabel } from "@/app/configuration/-components/methods/shared/ModelSelect";
import { ModelStatus, type ModelStatusType } from "./ModelStatus";

const text = (html: string) => html.replace(/<[^>]*>/g, "");

describe("ModelStatus", () => {
  const cases: [ModelStatusType, string, string, string][] = [
    ["checking", "Wait", "Checking...", "bg-secondary"],
    ["available", "Ready", "Available", "bg-emerald-500/10"],
    ["missing", "Missing", "Missing", "bg-red-500/10"],
    ["inuse", "In Use", "In Use", "bg-blue-500/10"],
  ];

  for (const [status, small, normal, tone] of cases) {
    test(`${status} shows its label and colour in both sizes`, () => {
      const sm = renderToStaticMarkup(
        <ModelStatus status={status} size="sm" />,
      );
      const md = renderToStaticMarkup(<ModelStatus status={status} />);
      expect(text(sm)).toBe(small);
      expect(text(md)).toBe(normal);
      expect(sm).toContain(tone);
      expect(md).toContain(tone);
      expect(sm).toContain("text-[10px]");
      expect(md).not.toContain("text-[10px]");
    });
  }

  test("a class from the caller wins over the badge's own height", () => {
    const html = renderToStaticMarkup(
      <ModelStatus status="available" size="sm" className="h-4" />,
    );
    expect(html).toContain(" h-4");
    expect(html).not.toContain(" h-5");
  });
});

describe("ModelOptionLabel", () => {
  const model = {
    id: "m",
    name: "My model",
    task: "detection" as const,
    architecture: null,
    sha256: "",
    source: "user" as const,
  };

  test("shows the name with Ready or Missing", () => {
    const label = (installed: boolean) =>
      text(
        renderToStaticMarkup(
          <ModelOptionLabel model={{ ...model, installed }} />,
        ),
      );
    expect(label(true)).toBe("My modelReady");
    expect(label(false)).toBe("My modelMissing");
  });
});

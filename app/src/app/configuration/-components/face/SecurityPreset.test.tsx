import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { FormProvider, useForm } from "react-hook-form";
import { makeConfig } from "@/lib/configFixture";
import type { BiopassConfig } from "@/types/config";
import { SecurityPreset } from "./SecurityPreset";

function Preset({ retries }: { retries: number }) {
  const config = makeConfig();
  config.methods.face.retries = retries;
  const form = useForm<BiopassConfig>({ defaultValues: config });
  return (
    <FormProvider {...form}>
      <SecurityPreset />
    </FormProvider>
  );
}

test("the default values select Balanced", () => {
  const html = renderToStaticMarkup(<Preset retries={5} />);
  expect(html).toContain('aria-checked="true">Balanced<');
  expect(html).toContain('aria-checked="false">Strict<');
  expect(html).toContain("The default");
});

test("values that match no preset select Custom", () => {
  const html = renderToStaticMarkup(<Preset retries={4} />);
  expect(html).toContain('aria-checked="true" disabled="">Custom<');
  expect(html).toContain("Change them under Advanced");
});

import type { ReactNode } from "react";
import { cn } from "@/lib/utils";

/** A settings card's heading: an icon on a gradient tile, then the title. */
export function SectionTitle({
  icon,
  gradient,
  children,
}: {
  icon: ReactNode;
  /** The tile's two gradient colour classes, e.g. "from-blue-500 to-cyan-500". */
  gradient: string;
  children: ReactNode;
}) {
  return (
    <h2 className="text-xl font-semibold mb-4 flex items-center gap-2">
      <span
        className={cn(
          "w-8 h-8 rounded-lg bg-linear-to-br flex items-center justify-center",
          gradient,
        )}
      >
        {icon}
      </span>
      {children}
    </h2>
  );
}

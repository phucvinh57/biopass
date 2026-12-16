import { AlertCircle, Loader2 } from "lucide-react";
import { Badge } from "@/components/ui/badge";
import { cn } from "@/lib/utils";

export type ModelStatusType = "checking" | "available" | "missing" | "inuse";

interface ModelStatusProps {
  status: ModelStatusType;
  className?: string;
  size?: "sm" | "default";
}

export function ModelStatus({
  status,
  className,
  size = "default",
}: ModelStatusProps) {
  const isSmall = size === "sm";
  const badgeClass = isSmall ? "text-[10px] px-1.5 h-5 gap-1" : "gap-1.5 h-6";
  const iconSize = isSmall ? 12 : 14;
  const dotClass = isSmall ? "w-1 h-1" : "w-1.5 h-1.5";

  if (status === "checking") {
    return (
      <Badge variant="secondary" className={cn(badgeClass, className)}>
        <Loader2 size={iconSize} className="animate-spin" />
        {isSmall ? "Wait" : "Checking..."}
      </Badge>
    );
  }

  if (status === "inuse") {
    return (
      <Badge
        className={cn(
          "bg-blue-500/10 text-blue-600 hover:bg-blue-500/20 dark:text-blue-400 border-blue-200 dark:border-blue-800",
          badgeClass,
          className,
        )}
      >
        <div className={`${dotClass} rounded-full bg-blue-500 animate-pulse`} />
        In Use
      </Badge>
    );
  }

  if (status === "available") {
    return (
      <Badge
        className={cn(
          "bg-emerald-500/10 text-emerald-600 hover:bg-emerald-500/20 dark:text-emerald-400 border-emerald-200 dark:border-emerald-800",
          badgeClass,
          className,
        )}
      >
        <div className={`${dotClass} rounded-full bg-emerald-500`} />
        {isSmall ? "Ready" : "Available"}
      </Badge>
    );
  }

  return (
    <Badge
      variant="destructive"
      className={cn(
        "bg-red-500/10 text-red-600 hover:bg-red-500/20 border-red-200 dark:text-red-400 dark:border-red-900/50 dark:bg-red-500/10",
        badgeClass,
        className,
      )}
    >
      <AlertCircle size={iconSize} className="dark:text-red-400" />
      Missing
    </Badge>
  );
}

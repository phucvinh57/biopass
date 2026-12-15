/** Options for setValue on a config field: mark the form changed and recheck it. */
export const FIELD_UPDATE = {
  shouldDirty: true,
  shouldValidate: true,
} as const;

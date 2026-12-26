import { z } from "zod";
import type { MqttMessage } from "./mqtt";

export const compartments = [1, 2, 3, 4, 5, 6];
const weight = z.number().finite().min(-10000).max(10000);
const sample = z.object({ first: weight, last: weight });
export type LidSample = z.infer<typeof sample>;
export const lidCycle = z.object({
  compartment: z.number().int().min(1).max(6),
  closed: sample,
  open: sample,
  returned: sample,
});
export type LidCycle = z.infer<typeof lidCycle>;
export const savedLidCycle = lidCycle.extend({ savedAt: z.string().datetime() });

export function stable(pair: LidSample) {
  return Math.abs(pair.first - pair.last) <= 0.033333 + 1e-9;
}
export function passes(cycle: LidCycle) {
  return (
    [cycle.closed, cycle.open, cycle.returned].every(stable) &&
    Math.abs(cycle.returned.last - cycle.closed.last) <= 0.1 + 1e-9
  );
}

const reading = z.object({
  deviceId: z.string(),
  compartment: lidCycle.shape.compartment,
  weight,
  isTake: z.literal(false),
  type: z.undefined(),
});

// Only use accepted live telemetry after the user confirms the lid position.
// Traffic is newest first. Ignore duplicate deliveries within the same scan.
export function lidSamples(messages: MqttMessage[], deviceId: string, since: number, now: number) {
  const latest = new Map<number, { at: number; weight: number }>();
  const pairs = new Map<number, LidSample>();
  for (const message of messages) {
    if (
      message.at <= since ||
      now - message.at > 180000 ||
      message.state !== "processed" ||
      message.test
    )
      continue;
    try {
      const parsed = reading.safeParse(JSON.parse(message.payload));
      if (!parsed.success || parsed.data.deviceId !== deviceId) continue;
      const { compartment, weight } = parsed.data;
      const last = latest.get(compartment);
      if (!last) latest.set(compartment, { at: message.at, weight });
      else if (!pairs.has(compartment) && last.at - message.at >= 10000)
        pairs.set(compartment, { first: weight, last: last.weight });
    } catch {
      // Ignore plain text and truncated traffic previews.
    }
  }
  return { latest, pairs };
}

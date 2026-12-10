import { createServerFn } from "@tanstack/react-start";
import { z } from "zod";
import { requireSupabaseAuth } from "@/integrations/supabase/auth-middleware";
import { rtcDb } from "./rtc-db";
import { refillMedicineKey, type BoxCommand } from "./box-control";

const roundSchema = z.object({
  deviceId: z.string().uuid(),
  compartment: z.number().int().min(1).max(6),
  date: z.string().date(),
});

export const confirmBoxRound = createServerFn({ method: "POST" })
  .middleware([requireSupabaseAuth])
  .validator(roundSchema)
  .handler(async ({ data, context }) => {
    const device = await context.supabase
      .from("devices")
      .select("id")
      .eq("id", data.deviceId)
      .eq("mode", "real")
      .maybeSingle();
    if (device.error) throw device.error;
    if (!device.data) throw new Error("BOX_NOT_ACCESSIBLE");
    const { supabaseAdmin } = await import("@/integrations/supabase/client.server");
    const result = await rtcDb(supabaseAdmin).rpc("confirm_box_compartment_manually", {
      _device_id: data.deviceId,
      _compartment: data.compartment,
      _date: data.date,
      _command_id: crypto.randomUUID(),
      _actor_id: context.userId,
    });
    if (result.error) {
      if (result.error.code === "PGRST202" || result.error.code === "42883")
        throw new Error("BOX_CONTROL_SETUP_REQUIRED");
      throw result.error;
    }
    return { confirmed: result.data };
  });

export const setBoxRefill = createServerFn({ method: "POST" })
  .middleware([requireSupabaseAuth])
  .validator(
    roundSchema.extend({
      action: z.enum(["start", "finish"]),
      refillId: z.string().uuid().optional(),
      tolerance: z.number().min(0.001).max(5),
      minimumDrop: z.number().min(0.001).max(5),
      automatic: z.boolean(),
    }),
  )
  .handler(async ({ data, context }) => {
    const device = await context.supabase
      .from("devices")
      .select("id,owner_id")
      .eq("id", data.deviceId)
      .eq("mode", "real")
      .maybeSingle();
    if (device.error) throw device.error;
    if (!device.data) throw new Error("BOX_NOT_ACCESSIBLE");
    const { boxRound, updateBoxControls, validateRefillDate } =
      await import("./box-control.server");
    const ownerId = device.data.owner_id;
    const today = await validateRefillDate(ownerId, data.date);
    const doses = await boxRound(data.deviceId, ownerId, data.compartment, data.date);
    const medicineKey = refillMedicineKey(doses);
    if (!doses.length) throw new Error("BOX_NO_ROUND");
    if (doses.every((dose) => dose.log)) throw new Error("REFILL_ROUND_TAKEN");
    if (data.action === "start" && data.date > today) {
      const current = await boxRound(data.deviceId, ownerId, data.compartment, today);
      if (current.some((dose) => !dose.log)) throw new Error("REFILL_PREVIOUS_PENDING");
    }
    const commandId = crypto.randomUUID();
    const refillId = data.action === "start" ? crypto.randomUUID() : data.refillId;
    await updateBoxControls(data.deviceId, async (controls) => {
      const key = String(data.compartment);
      const channel = controls[key] ?? {};
      if (channel.command && channel.command.id !== channel.acknowledgedId && !channel.error)
        throw new Error("BOX_COMMAND_PENDING");
      if (data.action === "start" && channel.refill) {
        if (
          channel.refill.date !== data.date ||
          (channel.refill.stage === "ready" && channel.refill.medicineKey === medicineKey)
        ) {
          const previous = await boxRound(
            data.deviceId,
            ownerId,
            data.compartment,
            channel.refill.date,
          );
          if (previous.some((dose) => !dose.log)) throw new Error("REFILL_PREVIOUS_PENDING");
        }
      }
      if (data.action === "finish" && channel.refill?.medicineKey !== medicineKey)
        throw new Error("REFILL_MEDICINES_CHANGED");
      if (
        data.action === "finish" &&
        (!refillId ||
          channel.refill?.id !== refillId ||
          channel.refill.date !== data.date ||
          channel.refill.stage !== "empty_ready")
      )
        throw new Error("REFILL_EMPTY_REQUIRED");
      const command: BoxCommand = {
        id: commandId,
        type: data.action === "start" ? "capture_empty" : "capture_loaded",
        sequence: (channel.command?.sequence ?? 0) + 1,
        compartment: data.compartment,
        scheduledDate: data.date,
        refillId,
        tolerance: data.action === "finish" ? channel.refill!.tolerance : data.tolerance,
        minimumDrop:
          data.action === "finish"
            ? (channel.refill!.minimumDrop ?? data.minimumDrop)
            : data.minimumDrop,
        automatic: data.automatic,
      };
      return {
        ...controls,
        [key]: {
          ...channel,
          error: undefined,
          command,
          refill:
            data.action === "start"
              ? {
                  id: refillId!,
                  date: data.date,
                  stage: "empty_pending",
                  tolerance: data.tolerance,
                  minimumDrop: data.minimumDrop,
                  automatic: data.automatic,
                  medicineKey,
                }
              : { ...channel.refill!, stage: "fill_pending", automatic: data.automatic },
        },
      };
    });
    return { refillId };
  });

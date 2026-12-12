import { createServerFn } from "@tanstack/react-start";
import { z } from "zod";
import { requireSupabaseAuth } from "@/integrations/supabase/auth-middleware";

export const getRtcSchedule = createServerFn({ method: "POST" })
  .middleware([requireSupabaseAuth])
  .validator(z.object({ deviceId: z.string().uuid() }))
  .handler(async ({ data, context }) => {
    const device = await context.supabase
      .from("devices")
      .select("id,owner_id,last_status")
      .eq("id", data.deviceId)
      .eq("owner_id", context.userId)
      .eq("mode", "real")
      .maybeSingle();
    if (device.error) throw device.error;
    if (!device.data) throw new Error("Box not accessible");
    const { readRtcSchedule } = await import("./rtc.server");
    const { pendingBoxCommands } = await import("./box-control");
    return {
      ...(await readRtcSchedule(data.deviceId, device.data.owner_id)),
      commands: pendingBoxCommands(device.data.last_status),
    };
  });

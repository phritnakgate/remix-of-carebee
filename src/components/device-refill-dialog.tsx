import { useState } from "react";
import { groupBoxDoses } from "@/lib/box-control";
import { useI18n } from "@/lib/i18n";
import { toDateKey, type Device } from "@/lib/medication";
import { useDoses } from "@/lib/queries";
import { BoxRoundCard } from "./box-round-card";
import { Dialog, DialogContent, DialogHeader, DialogTitle } from "./ui/dialog";

export function DeviceRefillDialog({
  device,
  now,
  onClose,
}: {
  device: Device;
  now: Date;
  onClose: () => void;
}) {
  const { t } = useI18n();
  const [compartment, setCompartment] = useState(1);
  const dates = Array.from({ length: 8 }, (_, offset) => {
    const date = new Date(now);
    date.setDate(date.getDate() + offset);
    return toDateKey(date);
  });
  const result = useDoses([device.owner_id], dates, now);
  const rounds = groupBoxDoses(result.doses).filter(
    (group) => group.grouped && group.deviceId === device.id && group.compartment === compartment,
  );
  const round =
    rounds.find((group) => group.date === dates[0]) ??
    rounds.find((group) => group.doses.some((dose) => !dose.log)) ??
    rounds[0];
  return (
    <Dialog
      open
      onOpenChange={(open) => {
        if (!open) onClose();
      }}
    >
      <DialogContent className="max-h-[90vh] overflow-y-auto sm:max-w-2xl">
        <DialogHeader>
          <DialogTitle>
            {device.name} · {t("boxSetupRefill")}
          </DialogTitle>
        </DialogHeader>
        <label className="flex items-center gap-3 text-sm font-medium">
          {t("compartment")}
          <select
            aria-label={t("compartment")}
            value={compartment}
            onChange={(event) => setCompartment(Number(event.target.value))}
            className="rounded-md border bg-background px-3 py-2"
          >
            {[1, 2, 3, 4, 5, 6].map((number) => (
              <option key={number} value={number}>
                #{number}
              </option>
            ))}
          </select>
        </label>
        {result.isLoading ? (
          <p>{t("loading")}</p>
        ) : round ? (
          <BoxRoundCard
            key={`${compartment}/${round.date}`}
            device={device}
            compartment={compartment}
            date={round.date}
            doses={round.doses}
            now={now}
            refillOnly
          />
        ) : (
          <p className="text-sm text-muted-foreground">{t("refillNoRound")}</p>
        )}
      </DialogContent>
    </Dialog>
  );
}

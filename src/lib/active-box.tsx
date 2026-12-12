import { createContext, useContext, type ReactNode } from "react";

const Ctx = createContext<string | null>(null);

export function ActiveBoxProvider({ userId, children }: { userId: string; children: ReactNode }) {
  return <Ctx.Provider value={userId}>{children}</Ctx.Provider>;
}

export function useActiveBox() {
  const ownerId = useContext(Ctx);
  if (!ownerId) throw new Error("useActiveBox must be used inside ActiveBoxProvider");
  return { ownerId };
}

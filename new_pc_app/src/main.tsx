import "@nayaccr/theme/tokens.css";
import "@nayaccr/ui/styles.css";
import "@nayaccr/theme/effects.css";
import "./styles/globals.css";

import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { QueryClientProvider } from "@tanstack/react-query";
import { RouterProvider } from "@tanstack/react-router";
import { NyaThemeProvider, ToastProvider } from "@nayaccr/ui";
import { DeviceConnectionProvider } from "@/components/providers/device-provider";
import { KeypadHubProvider } from "@/components/providers/keypad-provider";
import { AppPreferencesProvider } from "@/components/providers/preferences-provider";
import { createAppQueryClient } from "@/lib/queries";
import { createAppRouter } from "./router";

const queryClient = createAppQueryClient();
const router = createAppRouter(queryClient);

const rootElement = document.getElementById("root");
if (!rootElement) {
  throw new Error("Root element #root not found");
}

createRoot(rootElement).render(
  <StrictMode>
    <NyaThemeProvider defaultTheme="system" defaultAccent="cyan">
      <ToastProvider>
        <QueryClientProvider client={queryClient}>
          <AppPreferencesProvider>
            <DeviceConnectionProvider>
              <KeypadHubProvider>
                <RouterProvider router={router} />
              </KeypadHubProvider>
            </DeviceConnectionProvider>
          </AppPreferencesProvider>
        </QueryClientProvider>
      </ToastProvider>
    </NyaThemeProvider>
  </StrictMode>
);

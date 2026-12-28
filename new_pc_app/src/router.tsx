import type { QueryClient } from "@tanstack/react-query";
import {
  Link,
  Outlet,
  createMemoryHistory,
  createRootRouteWithContext,
  createRoute,
  createRouter,
} from "@tanstack/react-router";
import { Button, Card, EmptyState } from "@nayaccr/ui";
import { DesktopShell } from "@/components/layout/app-shell";
import { ConnectivityPage } from "@/pages/connectivity-page";
import { FirmwarePage } from "@/pages/firmware-page";
import { KeymapPage } from "@/pages/keymap-page";
import { KeypadPage } from "@/pages/keypad-page";
import { KnobPage } from "@/pages/knob-page";
import { LightingPage } from "@/pages/lighting-page";
import { OverviewPage } from "@/pages/overview-page";
import { SettingsPage } from "@/pages/settings-page";

export interface RouterContext {
  queryClient: QueryClient;
}

function renderDeckRoutePane(href: string) {
  switch (href) {
    case "/":
      return <OverviewPage />;
    case "/connectivity":
      return <ConnectivityPage />;
    case "/lighting":
      return <LightingPage />;
    case "/keymap":
      return <KeymapPage />;
    case "/knob":
      return <KnobPage />;
    case "/keypad":
      return <KeypadPage />;
    case "/settings":
      return <SettingsPage />;
    case "/firmware":
      return <FirmwarePage />;
    default:
      return <OverviewPage />;
  }
}

const rootRoute = createRootRouteWithContext<RouterContext>()({
  component: () => (
    <DesktopShell renderPane={({ href }) => renderDeckRoutePane(href)}>
      <Outlet />
    </DesktopShell>
  ),
  notFoundComponent: () => (
    <div className="mx-auto flex min-h-[60vh] max-w-lg items-center justify-center p-6">
      <Card className="w-full border-border/80 bg-card/85">
        <EmptyState
          empty
          emptyTitle="页面不存在"
          emptyDescription="当前路由未注册，请返回设备总览页。"
          action={
            <Link to="/">
              <Button variant="outline">返回总览与电量</Button>
            </Link>
          }
        />
      </Card>
    </div>
  ),
});

const overviewRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/",
  component: OverviewPage,
});

const connectivityRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/connectivity",
  component: ConnectivityPage,
});

const lightingRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/lighting",
  component: LightingPage,
});

const keymapRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/keymap",
  component: KeymapPage,
});

const settingsRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/settings",
  component: SettingsPage,
});

const keypadRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/keypad",
  component: KeypadPage,
});

const knobRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/knob",
  component: KnobPage,
});

const firmwareRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/firmware",
  component: FirmwarePage,
});

const routeTree = rootRoute.addChildren([
  overviewRoute,
  connectivityRoute,
  lightingRoute,
  keymapRoute,
  knobRoute,
  keypadRoute,
  settingsRoute,
  firmwareRoute,
]);

export function createAppRouter(queryClient: QueryClient) {
  return createRouter({
    routeTree,
    context: { queryClient },
    history: createMemoryHistory({
      initialEntries: ["/"],
    }),
  });
}

declare module "@tanstack/react-router" {
  interface Register {
    router: ReturnType<typeof createAppRouter>;
  }
}

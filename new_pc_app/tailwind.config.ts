import type { Config } from "tailwindcss";
import tailwindPreset from "@nayaccr/theme/tailwind";

const config: Config = {
  presets: [tailwindPreset],
  content: [
    "./index.html",
    "./src/**/*.{ts,tsx}",
    "../../NyaStack/packages/ui/src/**/*.{ts,tsx}",
  ],
  plugins: [],
};

export default config;

import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";

// During development the React app runs on :5173 and the C++ API on :8080.
// This proxy forwards every /api/* request to the backend so the frontend can
// just call "/api/..." with no CORS hassle. In production the backend can serve
// the built files directly (same origin), so the same paths keep working.
export default defineConfig({
  plugins: [react()],
  server: {
    port: 5173,
    proxy: {
      "/api": {
        target: "http://localhost:8080",
        changeOrigin: true,
      },
    },
  },
});

// App entry point and routing table.

import React from "react";
import ReactDOM from "react-dom/client";
import { BrowserRouter, Route, Routes } from "react-router-dom";

import Home from "./pages/Home";
import Searching from "./pages/Searching";
import Results from "./pages/Results";
import RoutePage from "./pages/RoutePage";
import Stats from "./pages/Stats";
import "./styles.css";

ReactDOM.createRoot(document.getElementById("root")!).render(
  <React.StrictMode>
    <BrowserRouter>
      <Routes>
        <Route path="/" element={<Home />} />
        <Route path="/searching/:token" element={<Searching />} />
        <Route path="/results/:token" element={<Results />} />
        <Route path="/route/:token/:index" element={<RoutePage />} />
        {/* Hidden internal dashboard — intentionally not linked from anywhere. */}
        <Route path="/stats" element={<Stats />} />
      </Routes>
    </BrowserRouter>
  </React.StrictMode>
);

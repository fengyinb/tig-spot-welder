#pragma once

// Starts the web server task (port 80):
//   /              status page, mirrors the LCD, updates twice a second
//   /setup         pre-flow, post-flow and arc time
//   /api/status    GET  JSON status
//   /api/settings  GET  JSON settings + allowed ranges
//                  POST preflow_ms, postflow_ms, arc_ms (form-encoded)
// Call from setup() after networkBegin().
void webBegin();

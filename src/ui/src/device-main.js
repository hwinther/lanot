// The page a device serves: that device, and nothing of a hub, which would not fit.
import { Device } from "./api.js";
import { standalone, start } from "./page.js";

start(() => standalone(new Device()));

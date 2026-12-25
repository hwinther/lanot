#include "prometheus/embedded_page.hpp"

#ifdef LANOT_HAS_WEB_PAGE
extern const unsigned char lanot_web_page[] asm("_binary_lanot_web_page_start");
extern const unsigned char lanot_web_page_end[] asm("_binary_lanot_web_page_end");
#else
#include "esp_log.h"
#endif

namespace prometheus {

WebPage embedded_page() {
  WebPage page;
#ifdef LANOT_HAS_WEB_PAGE
  page.data = lanot_web_page;
  page.size = static_cast<size_t>(lanot_web_page_end - lanot_web_page);
#else
  ESP_LOGW("server", "this image was built without the web UI");
#endif
  return page;
}

}  // namespace prometheus

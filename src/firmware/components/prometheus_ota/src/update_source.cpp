#include "prometheus_ota/update_source.hpp"

#include <strings.h>

#include <cstring>

namespace prometheus::ota {

bool UpdateSource::expand(const char* url, char (&out)[kMaxSourceUrl]) const {
  if (!make_source_url(url, rules_.target, rules_.board, out, rules_.scheme)) return false;
  HttpUrl parts;
  if (rules_.scheme != Scheme::kHttp || split_http_url(out, parts)) return true;
  out[0] = '\0';
  return false;
}

void UpdateSource::use_built_in() {
  stored_ = false;
  url_[0] = '\0';
  if (built_in_ != nullptr) expand(built_in_, url_);
}

lanot_err_t UpdateSource::set_built_in(const char* url) {
  if (built_in_ != nullptr) return LANOT_ERR_INVALID_STATE;
  char checked[kMaxSourceUrl];
  if (!expand(url, checked)) return LANOT_ERR_INVALID_ARG;
  built_in_ = url;
  if (!stored_) memcpy(url_, checked, sizeof url_);
  return LANOT_OK;
}

bool UpdateSource::begin(SourceStore& store) {
  store_ = &store;
  char text[kMaxSourceUrl];
  store.load(text);
  text[sizeof text - 1] = '\0';
  if (text[0] == '\0') return true;
  stored_ = expand(text, url_);
  if (!stored_) use_built_in();
  return stored_;
}

const char* UpdateSource::change(const char* url) {
  if (store_ == nullptr) return "The device has no place to store it";
  const bool remove = url[0] == '\0' || strcasecmp(url, "none") == 0;
  char checked[kMaxSourceUrl];
  if (!remove) {
    // As it was given it can be a little longer than what is fetched
    if (strlen(url) >= kMaxSourceUrl) return "The address is too long";
    if (!expand(url, checked)) {
      return rules_.scheme == Scheme::kHttp ? "Not a plain http:// address that can be used here"
                                            : "Not an https:// address that can be used here";
    }
  }
  if (!store_->save(remove ? "" : url)) return "Cannot store the address";
  if (remove) {
    use_built_in();
  } else {
    stored_ = true;
    memcpy(url_, checked, sizeof url_);
  }
  return nullptr;
}

const char* UpdateSource::describe() const {
  return stored_ ? "stored on the device" : url_[0] != '\0' ? "in the image" : "none";
}

}  // namespace prometheus::ota

/* hid.h - keyboard, mouse and gamepad from /dev/hidraw*; see hid.c */
#ifndef HID_H
#define HID_H
#include <poll.h>
#include <stdint.h>
typedef struct HidDev HidDev;
typedef struct {                        /* where what comes in goes */
  int  (*wants)(int c);                 /* is this key one to be taken from here? c: PS/2 set 1 scancode */
  void (*key)(int c, int down);
  void (*move)(int dx, int dy);         /* the mouse, in its own steps */
  void (*stick)(const double *s);       /* right, forward, turn, tilt, nearer: -1 to 1 */
  void (*button)(const char *name, int down);        /* pad1 to pad32, padup padright paddown padleft */
  void (*click)(int b, int down);       /* the mouse: 1 left, 2 right, 3 the wheel pressed */
  void (*wheel)(double n);              /* notches, away from you */
  int  all;                             /* there is no window: every key comes from here, control and alt as well, and wants is not asked */
} HidTo;
void hid_start(const HidTo *t);
void hid_focus(int on);                 /* call now and then while the window has the keyboard, and once when it loses it */
void hid_poll(void);
int  hid_fds(struct pollfd *p, int n);
int  hid_took(int c);                   /* the window tells of key c: 1 if it has been dealt with here */
int  hid_keyboard(void);                /* is one open */
void hid_again(void);                   /* trust the keyboard once more */
void hid_list(void (*say)(const char *, ...));
HidDev *hid_attach(int fd, int num, const char *name, const uint8_t *desc, int n);
#endif

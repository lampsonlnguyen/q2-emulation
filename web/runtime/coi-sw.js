// The QEMU-based runtime needed a service worker for its shared memory. This one removes itself.
self.addEventListener('install', () => self.skipWaiting());
self.addEventListener('activate', event => event.waitUntil(self.registration.unregister()));

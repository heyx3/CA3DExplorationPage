//Lets C++ threads work on hosts that can't send custom HTTP headers, such as GitHub Pages.
//
//Threads need SharedArrayBuffer, which browsers only allow on "cross-origin isolated" pages,
//   i.e. pages served with the two headers below.
//If the server didn't send them, this script installs itself as a service worker
//   (a proxy between the page and the network) which adds them, then reloads the page once.
//If the server did send them (e.g. emrun), it does nothing.
//
//Service workers need HTTPS or localhost, and this must be served as its own file beside index.html.

if (typeof window === 'undefined')
{
    //Running as the service worker.

    self.addEventListener('install', () => self.skipWaiting());
    self.addEventListener('activate', event => event.waitUntil(self.clients.claim()));

    self.addEventListener('fetch', event => {
        const request = event.request;
        //Browsers refuse to re-send this kind of request.
        if (request.cache === 'only-if-cached' && request.mode !== 'same-origin')
            return;

        event.respondWith(fetch(request).then(response => {
            //Opaque responses can't be read or rebuilt.
            if (response.status === 0)
                return response;

            const headers = new Headers(response.headers);
            headers.set('Cross-Origin-Opener-Policy', 'same-origin');
            headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
            return new Response(response.body, {
                status: response.status,
                statusText: response.statusText,
                headers
            });
        }));
    });
}
else
{
    //Running in the page.

    (async () => {
        //Remembers that we already reloaded, to prevent an infinite loop if it didn't help.
        const reloadedKey = 'coiReloaded';

        try
        {
            if (window.crossOriginIsolated)
            {
                sessionStorage.removeItem(reloadedKey);
                return;
            }

            if (sessionStorage.getItem(reloadedKey))
                throw new Error('The page still is not cross-origin isolated after reloading');
            if (!navigator.serviceWorker)
                throw new Error('Service workers are unavailable (they need HTTPS or localhost)');

            await navigator.serviceWorker.register(document.querySelector('script[src$="coi-serviceworker.js"]').src);
            await navigator.serviceWorker.ready;
            sessionStorage.setItem(reloadedKey, '1');
            window.location.reload();
        }
        catch (error)
        {
            console.error('Could not enable threads:', error);
            const message = document.createElement('p');
            message.style.color = '#fff';
            message.textContent = 'This page needs multithreading, which your browser is blocking. '
                                + 'Try leaving private browsing, or using a different browser.';
            document.body.prepend(message);
        }
    })();
}

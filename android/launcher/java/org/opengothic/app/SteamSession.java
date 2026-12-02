package org.opengothic.app;

import android.annotation.TargetApi;
import android.util.Log;

import org.bouncycastle.jce.provider.BouncyCastleProvider;

import java.io.Closeable;
import java.io.File;
import java.io.IOException;
import java.security.SecureRandom;
import java.security.Security;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CancellationException;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

import in.dragonbra.javasteam.depotdownloader.DepotDownloader;
import in.dragonbra.javasteam.depotdownloader.IDownloadListener;
import in.dragonbra.javasteam.depotdownloader.data.AppItem;
import in.dragonbra.javasteam.depotdownloader.data.DownloadItem;
import in.dragonbra.javasteam.enums.EResult;
import in.dragonbra.javasteam.protobufs.steamclient.SteammessagesAuthSteamclient.CAuthentication_AllowedConfirmation;
import in.dragonbra.javasteam.protobufs.steamclient.SteammessagesAuthSteamclient.EAuthSessionGuardType;
import in.dragonbra.javasteam.steam.authentication.AuthPollResult;
import in.dragonbra.javasteam.steam.authentication.AuthSession;
import in.dragonbra.javasteam.steam.authentication.AuthSessionDetails;
import in.dragonbra.javasteam.steam.authentication.AuthenticationException;
import in.dragonbra.javasteam.steam.authentication.CredentialsAuthSession;
import in.dragonbra.javasteam.steam.authentication.QrAuthSession;
import in.dragonbra.javasteam.steam.handlers.steamapps.License;
import in.dragonbra.javasteam.steam.handlers.steamapps.PICSProductInfo;
import in.dragonbra.javasteam.steam.handlers.steamapps.PICSRequest;
import in.dragonbra.javasteam.steam.handlers.steamapps.SteamApps;
import in.dragonbra.javasteam.steam.handlers.steamapps.callback.FreeLicenseCallback;
import in.dragonbra.javasteam.steam.handlers.steamapps.callback.LicenseListCallback;
import in.dragonbra.javasteam.steam.handlers.steamapps.callback.PICSProductInfoCallback;
import in.dragonbra.javasteam.steam.handlers.steamfriends.SteamFriends;
import in.dragonbra.javasteam.steam.handlers.steamfriends.callback.PersonaStateCallback;
import in.dragonbra.javasteam.steam.handlers.steamuser.LogOnDetails;
import in.dragonbra.javasteam.steam.handlers.steamuser.SteamUser;
import in.dragonbra.javasteam.steam.handlers.steamuser.callback.LoggedOffCallback;
import in.dragonbra.javasteam.steam.handlers.steamuser.callback.LoggedOnCallback;
import in.dragonbra.javasteam.steam.steamclient.SteamClient;
import in.dragonbra.javasteam.steam.steamclient.callbackmgr.CallbackManager;
import in.dragonbra.javasteam.steam.steamclient.callbacks.ConnectedCallback;
import in.dragonbra.javasteam.steam.steamclient.callbacks.DisconnectedCallback;
import in.dragonbra.javasteam.types.AsyncJobMultiple;
import in.dragonbra.javasteam.types.KeyValue;
import in.dragonbra.javasteam.types.SteamID;
import org.opengothic.launcher.R;

/**
 * One connection to Steam through JavaSteam (MIT): sign-in, the account's games and game downloads.
 * It signs in as the Steam client, the only kind of session allowed to download content.
 * Every method blocks; call them from a worker thread. JavaSteam needs Android 8 (java.time).
 */
@TargetApi(26)
final class SteamSession implements Closeable {
    private static final String TAG = "OpenGothic/Steam";

    static {
        // JavaSteam asks for the "BC" provider by name. Android ships a stripped one under that name, so replace it.
        Security.removeProvider("BC");
        Security.insertProviderAt(new BouncyCastleProvider(), 1);
    }

    /** Questions for the player; answers may come from any thread. */
    interface Prompt {
        /** Steam Guard code from the Steam app or e-mail. Complete with null to give up. */
        void code(boolean email, String emailHint, boolean wrong, CompletableFuture<String> answer);

        /** Steam waits for the sign-in to be approved in the Steam app. */
        void approve();

        /** QR sign-in: the link to show as a code, changes every few seconds. */
        void qr(String url);
    }

    interface Progress {
        void status(String text);

        /** Bytes done and the size of the whole download, 0 while unknown. */
        void bytes(long done, long total);
    }

    static final class Failure extends Exception {
        /** The session ended or was refused: sign in again. */
        final boolean signIn;

        Failure(String message, boolean signIn) {
            super(message);
            this.signIn = signIn;
        }
    }

    private final SteamClient client;
    private final CallbackManager manager;
    private final SteamUser user;
    private final SteamApps apps;
    private final SteamFriends friends;
    private final List<Closeable> subscriptions = new ArrayList<>();

    private volatile boolean running = true;
    private volatile boolean closing;

    private volatile CompletableFuture<Void> connected = new CompletableFuture<>();
    private volatile CompletableFuture<LoggedOnCallback> loggedOn = new CompletableFuture<>();
    private volatile CompletableFuture<List<License>> licenses = new CompletableFuture<>();
    private volatile DepotDownloader downloader;
    private volatile CredentialsAuthSession credentials;
    private volatile boolean emailCode;
    private volatile CompletableFuture<?> pending;
    private volatile CompletableFuture<?> codeRequest;
    private volatile Failure authFailure;
    private volatile long authDeadline;
    private volatile CompletableFuture<PersonaStateCallback> profile;
    private volatile SteamID me;

    SteamSession() {
        client = new SteamClient();
        manager = new CallbackManager(client);
        user = client.getHandler(SteamUser.class);
        apps = client.getHandler(SteamApps.class);
        friends = client.getHandler(SteamFriends.class);

        subscriptions.add(manager.subscribe(ConnectedCallback.class, c -> connected.complete(null)));
        subscriptions.add(manager.subscribe(DisconnectedCallback.class, c -> {
            if (!closing && !c.isUserInitiated()) failAll(new Failure(App.text(R.string.og_err_connection_lost), false));
        }));
        subscriptions.add(manager.subscribe(LoggedOnCallback.class, c -> loggedOn.complete(c)));
        subscriptions.add(manager.subscribe(LoggedOffCallback.class, c -> {
            // Only a token that stopped working means signing in again; another session of the account taking over does not
            Log.w(TAG, "logged off: " + c.getResult());
            failAll(new Failure(expired(c.getResult()) ? App.text(R.string.og_err_session_ended) : App.text(R.string.og_err_session_closed, c.getResult()),
                    expired(c.getResult())));
        }));
        subscriptions.add(manager.subscribe(LicenseListCallback.class, c -> {
            // Steam sends the list again after a new license, so a finished future is replaced
            CompletableFuture<List<License>> f = licenses.isDone() ? new CompletableFuture<>() : licenses;
            if (c.getResult() == EResult.OK) f.complete(c.getLicenseList());
            else f.completeExceptionally(new Failure(App.text(R.string.og_err_no_games_list), false));
            licenses = f;
        }));
        subscriptions.add(manager.subscribe(PersonaStateCallback.class, c -> {
            CompletableFuture<PersonaStateCallback> f = profile;
            if (f != null && c.getFriendId().equals(me)) f.complete(c);
        }));

        Thread pump = new Thread(() -> {
            while (running) manager.runWaitCallbacks(1000L);
        }, "steam-callbacks");
        pump.setDaemon(true);
        pump.start();
    }

    void connect() throws Failure {
        connected = new CompletableFuture<>();
        client.connect();
        await(connected, 30, App.text(R.string.og_err_no_answer));
    }

    /** The password goes to Steam encrypted by the library. Steam Guard goes through the prompt. */
    SteamStore.Session login(String account, String password, String device, final Prompt prompt) throws Failure {
        AuthSessionDetails details = new AuthSessionDetails();
        details.username = account;
        details.password = password;
        details.deviceFriendlyName = device;
        details.persistentSession = true;
        authDeadline = System.nanoTime() + TimeUnit.MINUTES.toNanos(5);
        try {
            CredentialsAuthSession auth = awaitAuth(client.getAuthentication().beginAuthSessionViaCredentials(details));
            credentials = auth;
            if (auth.getAllowedConfirmations().isEmpty()) throw new Failure(App.text(R.string.og_err_refused), false);
            CAuthentication_AllowedConfirmation confirmation = auth.getAllowedConfirmations().get(0);
            switch (confirmation.getConfirmationType()) {
                case k_EAuthSessionGuardType_None:
                    break;
                case k_EAuthSessionGuardType_DeviceConfirmation:
                    prompt.approve();
                    break;
                case k_EAuthSessionGuardType_EmailCode:
                case k_EAuthSessionGuardType_DeviceCode:
                    confirmCode(auth, confirmation, prompt);
                    break;
                default:
                    throw new Failure(App.text(R.string.og_err_refused), false);
            }
            return finish(pollAuth(auth));
        } catch (AuthenticationException | InterruptedException | ExecutionException | CancellationException e) {
            throw explain(e);
        } finally {
            credentials = null;
        }
    }

    /** Approves a waiting password sign-in with a Steam Guard code instead of the Steam app. */
    void sendCode(String code) throws Failure {
        CredentialsAuthSession auth = credentials;
        if (auth == null) throw new Failure(App.text(R.string.og_err_code_not_waiting), false);
        EAuthSessionGuardType type = emailCode ? EAuthSessionGuardType.k_EAuthSessionGuardType_EmailCode
                : EAuthSessionGuardType.k_EAuthSessionGuardType_DeviceCode;
        CompletableFuture<?> request = null;
        try {
            checkAuth();
            authRemaining();
            request = auth.sendSteamGuardCode(code, type);
            codeRequest = request;
            checkAuth();
            request.get(Math.min(TimeUnit.SECONDS.toNanos(30), authRemaining()), TimeUnit.NANOSECONDS);
        } catch (TimeoutException e) {
            throw new Failure(App.text(R.string.og_err_sign_in_no_answer), false);
        } catch (AuthenticationException | InterruptedException | ExecutionException | CancellationException e) {
            throw explain(e);
        } finally {
            if (codeRequest == request) codeRequest = null;
            if (request != null && !request.isDone()) request.cancel(true);
        }
    }

    /** Sign-in by scanning a QR code with the Steam app on another device. */
    SteamStore.Session loginQr(String device, final Prompt prompt) throws Failure {
        AuthSessionDetails details = new AuthSessionDetails();
        details.deviceFriendlyName = device;
        details.persistentSession = true;
        authDeadline = System.nanoTime() + TimeUnit.MINUTES.toNanos(5);
        try {
            QrAuthSession auth = awaitAuth(client.getAuthentication().beginAuthSessionViaQR(details));
            auth.setChallengeUrlChanged(s -> {
                if (s != null) prompt.qr(s.getChallengeUrl());
            });
            prompt.qr(auth.getChallengeUrl());
            return finish(pollAuth(auth));
        } catch (AuthenticationException | InterruptedException | ExecutionException | CancellationException e) {
            throw explain(e);
        }
    }

    private void confirmCode(CredentialsAuthSession auth, CAuthentication_AllowedConfirmation confirmation, Prompt prompt)
            throws AuthenticationException, InterruptedException, ExecutionException, Failure {
        EAuthSessionGuardType type = confirmation.getConfirmationType();
        emailCode = type == EAuthSessionGuardType.k_EAuthSessionGuardType_EmailCode;
        EResult mismatch = emailCode ? EResult.InvalidLoginAuthCode : EResult.TwoFactorCodeMismatch;
        boolean wrong = false;
        while (true) {
            checkAuth();
            authRemaining();
            CompletableFuture<String> answer = new CompletableFuture<>();
            prompt.code(emailCode, confirmation.getAssociatedMessage(), wrong, answer);
            String value = awaitAuth(answer);
            if (value == null || value.isEmpty()) throw new Failure(App.text(R.string.og_stopped), false);
            try {
                awaitAuth(auth.sendSteamGuardCode(value, type));
                return;
            } catch (ExecutionException e) {
                Throwable cause = e.getCause();
                if (!(cause instanceof AuthenticationException) || ((AuthenticationException) cause).getResult() != mismatch) throw e;
                wrong = true;
            }
        }
    }

    private AuthPollResult pollAuth(AuthSession auth) throws AuthenticationException, InterruptedException, ExecutionException, Failure {
        // JavaSteam 1.8 polls only once after a code and treats Steam's interval in seconds as milliseconds.
        while (true) {
            checkAuth();
            authRemaining();
            AuthPollResult result = awaitAuth(auth.pollAuthSessionStatus());
            if (result != null) return result;
            CompletableFuture<Void> delay = new CompletableFuture<>();
            pending = delay;
            try {
                checkAuth();
                float seconds = auth.getPollingInterval();
                long interval = Float.isFinite(seconds) && seconds > 0 ? Math.max(1L, (long) Math.ceil(seconds * 1000.0)) : 1000L;
                delay.get(Math.min(TimeUnit.MILLISECONDS.toNanos(interval), authRemaining()), TimeUnit.NANOSECONDS);
            } catch (TimeoutException ignored) {
                // The next poll starts after Steam's requested interval.
            } finally {
                pending = null;
            }
        }
    }

    private long authRemaining() throws Failure {
        long remaining = authDeadline - System.nanoTime();
        if (remaining <= 0) throw new Failure(App.text(R.string.og_err_request_expired), false);
        return remaining;
    }

    private void checkAuth() throws Failure {
        if (authFailure != null) throw authFailure;
        if (!running) throw new Failure(App.text(R.string.og_stopped), false);
    }

    private <T> T awaitAuth(CompletableFuture<T> future) throws InterruptedException, ExecutionException, Failure {
        pending = future;
        try {
            checkAuth();
            return future.get(authRemaining(), TimeUnit.NANOSECONDS);
        } catch (TimeoutException e) {
            throw new Failure(App.text(R.string.og_err_request_expired), false);
        } finally {
            pending = null;
            if (!future.isDone()) future.cancel(true);
        }
    }

    private SteamStore.Session finish(AuthPollResult result) throws Failure {
        checkAuth();
        resume(new SteamStore.Session(result.getAccountName(), result.getRefreshToken()));
        return new SteamStore.Session(result.getAccountName(), result.getRefreshToken());
    }

    /** Signs in with the kept session: no password, no code. */
    void resume(SteamStore.Session session) throws Failure {
        loggedOn = new CompletableFuture<>();
        licenses = new CompletableFuture<>();
        depotAccess = null;
        LogOnDetails details = new LogOnDetails();
        details.setUsername(session.account);
        details.setAccessToken(session.refreshToken);
        details.setShouldRememberPassword(true);
        // A login ID per connection, so the library screen and a download can be signed in at the same time
        details.setLoginID(new SecureRandom().nextInt(Integer.MAX_VALUE - 1) + 1);
        user.logOn(details);
        LoggedOnCallback r = await(loggedOn, 30, App.text(R.string.og_err_sign_in_no_answer));
        if (r.getResult() != EResult.OK) {
            throw new Failure(expired(r.getResult()) ? "Your Steam session has ended. Sign in again." : "Steam refused the sign-in (" + r.getResult() + ").",
                    expired(r.getResult()));
        }
    }

    /** Which of the apps the account owns. */
    Set<Integer> owned(Set<Integer> wanted) throws Failure {
        Set<Integer> ret = new HashSet<>(wanted);
        ret.retainAll(depotAccess());
        return ret;
    }

    private Set<Integer> depotAccess;

    /** Depots the account's licenses cover: the same check DepotDownloader makes, so owned DLC counts and other DLC does not. */
    private Set<Integer> depotAccess() throws Failure {
        if (depotAccess != null) return depotAccess;
        Set<Integer> ret = new HashSet<>();
        for (PICSProductInfo info : licensedPackages()) {
            for (KeyValue id : info.getKeyValues().get("appids").getChildren()) ret.add(id.asInteger(0));
            for (KeyValue id : info.getKeyValues().get("depotids").getChildren()) ret.add(id.asInteger(0));
        }
        depotAccess = ret;
        return ret;
    }

    /** Product info of every package the account has a license for: licenses are packages, and packages list apps and depots. */
    private List<PICSProductInfo> licensedPackages() throws Failure {
        List<PICSRequest> requests = new ArrayList<>();
        for (License l : await(licenses, 30, App.text(R.string.og_err_no_games_list))) {
            requests.add(new PICSRequest(l.getPackageID(), l.getAccessToken()));
        }
        List<PICSProductInfo> ret = new ArrayList<>();
        if (requests.isEmpty()) return ret;
        AsyncJobMultiple<PICSProductInfoCallback> job = apps.picsGetProductInfo(Collections.<PICSRequest>emptyList(), requests);
        // The default 10 s is short for a large library
        job.setTimeout(60_000L);
        for (PICSProductInfoCallback c : await(job.toFuture(), 60, App.text(R.string.og_err_no_games_list)).getResults()) {
            ret.addAll(c.getPackages().values());
        }
        return ret;
    }

    /** Caches which launcher games the account owns and their download languages. */
    void readLibrary(SteamStore store) throws Failure {
        Set<Integer> ids = new HashSet<>();
        for (Library.Game g : Library.GAMES) ids.add(g.appId);
        // Archolos's voice-overs are DLC the account adds on Steam
        ids.add(POLISH_VOICES);
        ids.add(RUSSIAN_VOICES);
        Set<Integer> mine = owned(ids);
        for (Library.Game g : Library.GAMES) {
            Map<String, Long> sizes = languages(g.appId);
            Log.i(TAG, "library: " + g.folder + " " + sizes);
            store.saveLanguages(g.appId, sizes);
        }
        store.saveOwned(mine);
        PersonaStateCallback self = profile();
        if (self != null) store.saveProfile(self.getName(), avatar(self.getAvatarHash()));
    }

    /** The account's public profile: display name and avatar. Null when Steam does not answer. */
    private PersonaStateCallback profile() {
        me = client.getSteamID();
        if (me == null) return null;
        CompletableFuture<PersonaStateCallback> f = new CompletableFuture<>();
        profile = f;
        friends.requestFriendInfo(me, 0);
        try {
            return f.get(15, TimeUnit.SECONDS);
        } catch (InterruptedException | ExecutionException | TimeoutException | CancellationException e) {
            return null;
        } finally {
            profile = null;
        }
    }

    /** The avatar on Steam's image server, null for the default one. */
    private static String avatar(byte[] hash) {
        StringBuilder hex = new StringBuilder();
        boolean set = false;
        for (byte b : hash) {
            hex.append(String.format(Locale.ROOT, "%02x", b & 0xFF));
            set |= b != 0;
        }
        return set ? "https://avatars.steamstatic.com/" + hex + "_full.jpg" : null;
    }

    /** Adds a free game to the account, the same as "Add to library" on the store page. */
    void claimFree(int appId) throws Failure {
        licenses = new CompletableFuture<>();
        depotAccess = null;
        FreeLicenseCallback r = await(apps.requestFreeLicense(appId).toFuture(), 30, App.text(R.string.og_err_license_no_answer));
        if (r.getResult() != EResult.OK) throw new Failure(App.text(R.string.og_err_license_refused, r.getResult()), false);
        await(licenses, 30, App.text(R.string.og_err_no_games_list));
    }

    /**
     * Download size per language of the Windows version: shared depots plus the language's own.
     * The key is "" when the game has no language depots.
     */
    Map<String, Long> languages(int appId) throws Failure {
        long shared = 0;
        Map<String, Long> own = new LinkedHashMap<>();
        for (Depot d : depots(appId)) {
            if (d.fromApp || d.optional || !downloads(d)) continue;
            if (d.language.isEmpty()) {
                shared += d.size;
            } else {
                Long previous = own.get(d.language);
                own.put(d.language, (previous == null ? 0 : previous) + d.size);
            }
        }
        Map<String, Long> ret = new LinkedHashMap<>();
        if (own.isEmpty()) ret.put("", shared);
        // Without a depot of its own, English is the shared files (Gothic has depots only for its other languages)
        else if (!own.containsKey("english")) ret.put("english", shared);
        for (Map.Entry<String, Long> e : own.entrySet()) ret.put(e.getKey(), shared + e.getValue());
        Long polishVoices = null;
        for (Depot d : depots(appId)) if (d.id == POLISH_VOICES) polishVoices = d.size;
        if (polishVoices != null) {
            for (Map.Entry<String, Long> e : ret.entrySet()) if (!hasOwnVoices(e.getKey())) e.setValue(e.getValue() + polishVoices);
        }
        return ret;
    }

    /**
     * Archolos has optional Polish and Russian voice packs, and either one replaces the voices of every language.
     * Its Polish and Russian depots already carry their own voices; the other languages get the original Polish ones.
     */
    private static final int POLISH_VOICES = 1495950;
    private static final int RUSSIAN_VOICES = 2887650;

    /** The DLC of Archolos with the voice-over in a Steam language. */
    static int voicePack(String language) {
        return "russian".equals(language) ? RUSSIAN_VOICES : POLISH_VOICES;
    }

    static boolean hasOwnVoices(String language) {
        return "polish".equals(language) || "russian".equals(language);
    }

    /**
     * Whether a depot belongs to the chosen language, as DepotDownloader would pick it, without the voice packs that do not fit.
     * The voices are a Steam language the player picked for Archolos, or "" for the ones of the language.
     */
    private static boolean wanted(Depot d, String language, String voices) {
        if (d.optional) {
            if (voices.isEmpty()) voices = hasOwnVoices(language) ? language : "polish";
            if (voices.equals(language)) return false;
            return d.id == voicePack(voices);
        }
        return d.language.isEmpty() || d.language.equals(language.isEmpty() ? "english" : language);
    }

    /** DLC only downloads when the account owns it or the app is free to download, as DepotDownloader decides. */
    private boolean downloads(Depot d) throws Failure {
        return !d.dlc || d.free || depotAccess().contains(d.id);
    }

    private static final class Depot {
        final int id;
        final String language;
        final long size;
        final boolean dlc;
        /** The whole app downloads without a license, Archolos for example. */
        final boolean free;
        /** DLC the player turns on in Steam, such as Archolos's voice packs. */
        final boolean optional;
        /** Files of another app, such as Gothic II's for Archolos or redistributables. */
        final boolean fromApp;

        Depot(int id, String language, long size, boolean dlc, boolean free, boolean optional, boolean fromApp) {
            this.id = id;
            this.language = language;
            this.size = size;
            this.dlc = dlc;
            this.free = free;
            this.optional = optional;
            this.fromApp = fromApp;
        }
    }

    /** Windows depots of the app as DepotDownloader would consider them. */
    private List<Depot> depots(int appId) throws Failure {
        List<Depot> ret = new ArrayList<>();
        PICSProductInfo info = appInfo(appId);
        if (info == null) return ret;
        boolean free = info.getKeyValues().get("common").get("FreeToDownload").asBoolean(false);
        for (KeyValue depot : info.getKeyValues().get("depots").getChildren()) {
            if (!depot.getName().matches("[0-9]+") || depot.getChildren().isEmpty()) continue;
            KeyValue config = depot.get("config");
            String os = config.get("oslist").getValue();
            String language = config.get("language").getValue();
            if (os != null && !os.isEmpty() && !os.contains("windows")) continue;
            if ("1".equals(config.get("lowviolence").getValue())) continue;
            ret.add(new Depot(Integer.parseInt(depot.getName()), language == null ? "" : language,
                    depot.get("manifests").get("public").get("size").asLong(0), depot.get("dlcappid").getValue() != null, free,
                    config.get("optionaldlc").getValue() != null, depot.get("depotfromapp").getValue() != null));
        }
        return ret;
    }

    private PICSProductInfo appInfo(int appId) throws Failure {
        Long token = await(apps.picsGetAccessTokens(appId).toFuture(), 30, App.text(R.string.og_err_no_details)).getAppTokens().get(appId);
        PICSRequest request = new PICSRequest(appId, token != null ? token : 0L);
        for (PICSProductInfoCallback c : await(apps.picsGetProductInfo(request).toFuture(), 30, App.text(R.string.og_err_no_details)).getResults()) {
            PICSProductInfo info = c.getApps().get(appId);
            if (info != null) return info;
        }
        return null;
    }

    /**
     * Downloads the Windows version in the chosen language into the folder. An interrupted download continues
     * from the files already there.
     */
    void download(int appId, File dir, String language, String voices, final Progress progress) throws Failure {
        List<License> list = await(licenses, 30, App.text(R.string.og_err_no_games_list));
        final boolean resume = dir.exists();
        // DepotDownloader can record a depot as finished before all of its chunks are written, and its verify option does nothing.
        // Without the record it checks every file already there and downloads only the parts that do not match.
        File record = new File(new File(dir, ".DepotDownloader"), "depot.config");
        if (record.exists() && !record.delete()) Log.w(TAG, "cannot reset " + record);
        final CompletableFuture<Void> done = new CompletableFuture<>();
        final Failure[] failed = {null};

        // DepotDownloader reports each depot's fraction; Steam's manifest sizes turn them into bytes of the whole game.
        // The total holds the depots that will download up front; a depot the app info did not list joins once Steam sends it.
        final Map<Integer, Long> depotSizes = new HashMap<>();
        final Set<Integer> counted = new HashSet<>();
        final List<Integer> picked = new ArrayList<>();
        for (Depot d : depots(appId)) {
            if (!wanted(d, language, voices)) continue;
            picked.add(d.id);
            // Another app's files count once they arrive, as before
            if (d.fromApp) continue;
            depotSizes.put(d.id, d.size);
            if (downloads(d)) counted.add(d.id);
        }
        final Map<Integer, Long> arrived = new HashMap<>();
        final Set<Integer> listed = new HashSet<>();
        final Object lock = new Object();

        IDownloadListener listener = new IDownloadListener() {
            @Override
            public void onItemAdded(DownloadItem item) {
            }

            @Override
            public void onDownloadStarted(DownloadItem item) {
                progress.status(App.text(R.string.og_downloading));
            }

            @Override
            public void onDownloadCompleted(DownloadItem item) {
                done.complete(null);
            }

            @Override
            public void onDownloadFailed(DownloadItem item, Throwable error) {
                failed[0] = new Failure(App.text(R.string.og_err_download, error.getMessage()), false);
                done.complete(null);
            }

            @Override
            public void onStatusUpdate(String message) {
                progress.status(message);
            }

            @Override
            public void onFileCompleted(int depotId, String fileName, float depotPercentComplete) {
                part(depotId, depotPercentComplete, -1, false);
            }

            @Override
            public void onChunkCompleted(int depotId, float depotPercentComplete, long compressedBytes, long uncompressedBytes) {
                part(depotId, depotPercentComplete, uncompressedBytes, false);
            }

            @Override
            public void onDepotCompleted(int depotId, long compressedBytes, long uncompressedBytes) {
                // Every depot but the last reports this once its files are queued, while their chunks still download
                part(depotId, -1, uncompressedBytes, true);
            }

            /**
             * DepotDownloader's percentage divides by the files it has gone through so far, so it starts near 100%.
             * Bytes unpacked count until all files are listed; from then on the percentage is right and also counts files already on the phone.
             */
            private void part(int depotId, float fraction, long depotBytes, boolean allListed) {
                long got = 0;
                long total = 0;
                synchronized (lock) {
                    counted.add(depotId);
                    if (allListed) listed.add(depotId);
                    Long size = depotSizes.get(depotId);
                    Long before = arrived.get(depotId);
                    long have = Math.max(before != null ? before : 0, depotBytes);
                    if (size != null && fraction >= 0 && listed.contains(depotId)) have = Math.max(have, (long) (Math.min(1.f, fraction) * size));
                    arrived.put(depotId, have);
                    for (int id : counted) {
                        Long known = depotSizes.get(id);
                        Long bytes = arrived.get(id);
                        long done = bytes != null ? bytes : 0;
                        // A depot Steam's app info did not list counts only what has arrived
                        total += known != null ? known : done;
                        got += known != null ? Math.min(done, known) : done;
                    }
                }
                progress.bytes(got, total);
            }
        };

        // Every step keeps a fixed buffer of chunks (about 1 MB each, twice while unpacking).
        // When writing to storage is the slowest step those buffers stay full, so a few downloads and enough writers keep memory well inside the heap
        int megabytes = (int) (Runtime.getRuntime().maxMemory() / (1024 * 1024));
        int chunks = Math.max(4, Math.min(12, megabytes / 64));
        int cores = Runtime.getRuntime().availableProcessors();
        DepotDownloader d = new DepotDownloader(client, list, false, false, chunks, Math.max(2, Math.min(4, cores)), 4, true, null);
        downloader = d;
        try {
            d.addListener(listener);
            // Windows files for every architecture in the chosen language; depots without a language come along.
            // The list is explicit so voice packs that do not fit the language stay out.
            d.add(new AppItem(appId, false, dir.getAbsolutePath(), null, null, false, "windows", true, null,
                    false, language.isEmpty() ? null : language, false,
                    picked, Collections.<Long>emptyList(), resume, false));
            d.finishAdding();
            while (!done.isDone() && running) {
                try {
                    done.get(1, TimeUnit.SECONDS);
                } catch (TimeoutException ignored) {
                    // Still downloading
                } catch (ExecutionException | InterruptedException e) {
                    break;
                }
            }
            if (!running && !done.isDone()) throw new Failure(App.text(R.string.og_paused), false);
            if (failed[0] != null) throw failed[0];
        } finally {
            downloader = null;
            try {
                d.close();
            } catch (Exception ignored) {
                // Already stopped
            }
        }
    }

    /** Stops whatever is running; downloaded files stay for the next attempt. */
    void cancel() {
        running = false;
        DepotDownloader d = downloader;
        if (d != null) {
            try {
                d.close();
            } catch (Exception ignored) {
                // Already stopped
            }
        }
        failAll(new Failure(App.text(R.string.og_stopped), false));
    }

    @Override
    public void close() {
        closing = true;
        cancel();
        try {
            if (client.isConnected()) user.logOff();
            client.disconnect();
        } catch (Exception ignored) {
            // Already disconnected
        }
        for (Closeable c : subscriptions) {
            try {
                c.close();
            } catch (IOException ignored) {
                // Nothing to release
            }
        }
        subscriptions.clear();
    }

    private static boolean expired(EResult r) {
        return r == EResult.AccessDenied || r == EResult.InvalidPassword || r == EResult.Expired
                || r == EResult.InvalidLoginAuthCode || r == EResult.AccountDisabled;
    }

    private void failAll(Failure f) {
        authFailure = f;
        CompletableFuture<?> auth = pending;
        if (auth != null) auth.completeExceptionally(f);
        CompletableFuture<?> code = codeRequest;
        if (code != null) code.completeExceptionally(f);
        connected.completeExceptionally(f);
        loggedOn.completeExceptionally(f);
        licenses.completeExceptionally(f);
    }

    private <T> T await(CompletableFuture<T> future, int seconds, String timeout) throws Failure {
        try {
            return future.get(seconds, TimeUnit.SECONDS);
        } catch (TimeoutException e) {
            throw new Failure(timeout, false);
        } catch (InterruptedException | ExecutionException | CancellationException e) {
            throw explain(e);
        }
    }

    private static Failure explain(Throwable e) {
        if (e instanceof InterruptedException) Thread.currentThread().interrupt();
        if (e instanceof CancellationException || e instanceof InterruptedException) return new Failure(App.text(R.string.og_stopped), false);
        if (e instanceof ExecutionException && e.getCause() != null) e = e.getCause();
        if (e instanceof Failure) return (Failure) e;
        if (e instanceof AuthenticationException) {
            EResult r = ((AuthenticationException) e).getResult();
            if (r == EResult.InvalidPassword) return new Failure(App.text(R.string.og_err_wrong_password), false);
            if (r == EResult.RateLimitExceeded || r == EResult.AccountLoginDeniedThrottle) return new Failure(App.text(R.string.og_err_too_many_attempts), false);
            if (r == EResult.TwoFactorCodeMismatch || r == EResult.InvalidLoginAuthCode) return new Failure(App.text(R.string.og_code_wrong), false);
            if (r == EResult.Expired || r == EResult.FileNotFound) return new Failure(App.text(R.string.og_err_request_expired), false);
            return new Failure(r != null ? App.text(R.string.og_err_refused_code, r) : App.text(R.string.og_err_refused), false);
        }
        String m = e.getMessage();
        return new Failure(m != null && !m.isEmpty() ? m : e.getClass().getSimpleName(), false);
    }
}

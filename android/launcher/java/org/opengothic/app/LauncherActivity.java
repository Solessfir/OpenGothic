package org.opengothic.app;

import android.Manifest;
import android.app.ActivityOptions;
import android.app.ApplicationExitInfo;
import android.annotation.TargetApi;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.Typeface;
import android.graphics.Matrix;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputFilter;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.BulletSpan;
import android.text.style.ForegroundColorSpan;
import android.text.style.RelativeSizeSpan;
import android.text.style.StyleSpan;
import android.text.TextWatcher;
import android.text.format.Formatter;
import android.util.Log;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.PopupWindow;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.OnBackPressedCallback;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.appcompat.app.AppCompatDelegate;
import androidx.appcompat.widget.PopupMenu;
import androidx.core.content.ContextCompat;
import androidx.core.content.res.ResourcesCompat;
import androidx.core.graphics.Insets;
import androidx.core.os.LocaleListCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import org.opengothic.launcher.R;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.DateFormat;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/** The library: one screen per game with its Steam art, state and the one action that fits. */
public final class LauncherActivity extends AppCompatActivity {
    private static final int PICK_ARCHIVE = 1;
    private static final int PICK_FOLDER = 8;
    private static final int SIGN_IN = 2;
    private static final int BACKUP = 5;
    private static final int RESTORE = 6;
    private static final int PICK_SHOTS = 7;
    private static final long REFRESH_INTERVAL = 10 * 60 * 1000;

    private static volatile boolean refreshing;
    private static volatile long refreshed;
    private static volatile String refreshError;
    private static volatile boolean libraryFailed;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private SharedPreferences prefs;
    private SteamStore store;
    private int selected;
    private boolean importing;
    private boolean launching;
    /** Command-line options for the next start, see launchFromIntent. */
    private String launchArgs = "";
    private Library.Game pending;
    /** The open report dialog's answer to the screenshot picker. */
    private java.util.function.Consumer<List<Uri>> shotsPicked;

    private final View[] covers = new View[Library.GAMES.length];
    private ImageView hero;
    private ImageView logo;
    private TextView title;
    private TextView status;
    private ProgressBar progress;
    private Button primary;
    private Button secondary;
    private Button plain;
    private ImageButton more;
    private View account;
    private TextView accountInitial;
    private TextView accountName;
    private ImageView accountAvatar;
    private String shownAvatar;
    private Button signIn;
    private Button update;
    private Bitmap heroImage;

    private View sheetDim;
    private TextView sheetTitle;
    private TextView sheetSize;
    private RadioGroup languages;
    private Button sheetDownload;
    private OnBackPressedCallback closeSheet;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        Importer.releaseStaleGrants(this);
        setContentView(R.layout.og_launcher);
        // Once laid out, after onCreate has set up every view; rows added later get theirs where they are added
        final View page = findViewById(R.id.og_root);
        page.getViewTreeObserver().addOnGlobalLayoutListener(new android.view.ViewTreeObserver.OnGlobalLayoutListener() {
            @Override
            public void onGlobalLayout() {
                page.getViewTreeObserver().removeOnGlobalLayoutListener(this);
                addFocusRings(page);
            }
        });
        prefs = getSharedPreferences("launcher", MODE_PRIVATE);
        store = new SteamStore(getApplicationContext());
        selected = 1;
        for (int i = 0; i < Library.GAMES.length; ++i) {
            if (Library.GAMES[i].folder.equals(prefs.getString("selected", "Gothic2"))) selected = i;
        }

        View root = findViewById(R.id.og_root);
        ViewCompat.setOnApplyWindowInsetsListener(root, (v, insets) -> {
            Insets cutout = insets.getInsets(WindowInsetsCompat.Type.displayCutout());
            v.setPadding(cutout.left, cutout.top, cutout.right, cutout.bottom);
            return insets;
        });
        hero = findViewById(R.id.og_hero);
        hero.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> alignHero());
        logo = findViewById(R.id.og_logo);
        title = findViewById(R.id.og_title);
        status = findViewById(R.id.og_status);
        progress = findViewById(R.id.og_progress);
        primary = findViewById(R.id.og_primary);
        // The first gamepad press leaves touch mode, and Android then focuses the first focusable view, a cover;
        // it announces the change just before, so that focus can go to the main button instead of switching games
        getWindow().getDecorView().getViewTreeObserver().addOnTouchModeChangeListener(inTouchMode -> {
            if (inTouchMode) return;
            leavingTouchMode = true;
            handler.post(() -> leavingTouchMode = false);
        });
        secondary = findViewById(R.id.og_secondary);
        plain = findViewById(R.id.og_plain);
        more = findViewById(R.id.og_more);
        more.setOnClickListener(this::showMore);
        account = findViewById(R.id.og_account);
        account.setOnClickListener(this::showAccount);
        accountInitial = findViewById(R.id.og_account_initial);
        accountName = findViewById(R.id.og_account_name);
        accountAvatar = findViewById(R.id.og_account_avatar);
        accountAvatar.setClipToOutline(true);
        signIn = findViewById(R.id.og_sign_in);
        Button language = findViewById(R.id.og_language);
        language.setText(languageName(getResources().getConfiguration().getLocales().get(0)));
        language.setOnClickListener(v -> showLanguage());
        signIn.setOnClickListener(v -> signIn());
        update = findViewById(R.id.og_update);
        ((TextView) findViewById(R.id.og_brand)).setText(getString(R.string.og_brand) + " " + Updates.installedVersion(this));
        update.setOnClickListener(v -> showUpdate());

        int[] ids = {R.id.og_cover0, R.id.og_cover1, R.id.og_cover2};
        for (int i = 0; i < covers.length; ++i) {
            final int index = i;
            final Library.Game game = Library.GAMES[i];
            covers[i] = findViewById(ids[i]);
            covers[i].setContentDescription(game.title);
            covers[i].setOnClickListener(v -> {
                select(index);
                // A on a focused cover runs the main button, usually Play; a tap only selects the game
                if (!v.isInTouchMode() && primary.getVisibility() == View.VISIBLE && primary.isEnabled()) primary.performClick();
            });
            // With a gamepad, moving to a cover selects the game, and the selection ring shows the focus instead of a second ring
            covers[i].setOnFocusChangeListener((v, focused) -> {
                if (!focused) return;
                if (leavingTouchMode && primary.getVisibility() == View.VISIBLE) {
                    primary.requestFocus();
                    return;
                }
                // A refresh that hid every button, or leaving touch mode, pushes focus here: send it on to the selected game
                if (rendering || leavingTouchMode) {
                    if (index != selected) covers[selected].requestFocus();
                } else {
                    select(index);
                }
            });
            covers[i].setForeground(new android.graphics.drawable.ColorDrawable(android.graphics.Color.TRANSPARENT));
            final ImageView image = covers[i].findViewById(R.id.og_cover_image);
            final TextView label = covers[i].findViewById(R.id.og_cover_label);
            image.setClipToOutline(true);
            label.setText(game.name);
            Art.load(this, game.appId, Art.COVER, bitmap -> {
                image.setImageBitmap(bitmap);
                label.setVisibility(View.GONE);
            });
        }

        sheetDim = findViewById(R.id.og_sheet_dim);
        sheetDim.setOnClickListener(v -> closeSheet());
        sheetTitle = findViewById(R.id.og_sheet_title);
        sheetSize = findViewById(R.id.og_sheet_size);
        languages = findViewById(R.id.og_languages);
        languages.setOnCheckedChangeListener((group, id) -> updateSheetSize());
        sheetDownload = findViewById(R.id.og_sheet_download);
        sheetDownload.setOnClickListener(v -> {
            View checked = languages.findViewById(languages.getCheckedRadioButtonId());
            if (checked == null) return;
            closeSheet();
            startDownload(game(), (String) checked.getTag());
        });
        findViewById(R.id.og_sheet_close).setOnClickListener(v -> closeSheet());
        closeSheet = new OnBackPressedCallback(false) {
            @Override
            public void handleOnBackPressed() {
                closeSheet();
            }
        };
        getOnBackPressedDispatcher().addCallback(this, closeSheet);

        showGame();
        if (saved == null) launchFromIntent(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        launchFromIntent(intent);
    }

    /**
     * Debug start from adb, with the game's command-line options:
     * adb shell am start -n org.opengothic.launcher/org.opengothic.app.LauncherActivity --es game Gothic2 --es args "-save q10"
     */
    private void launchFromIntent(Intent intent) {
        String args = intent.getStringExtra("args");
        if (args == null) return;
        intent.removeExtra("args");
        String folder = intent.getStringExtra("game");
        if (folder != null) select(indexOf(folder));
        launchArgs = args.replace('\n', ' ').trim();
        play();
    }

    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        // Portrait only shows behind the feedback dialog, but Play and the menu button should still fit a phone
        final boolean portrait = config.orientation == Configuration.ORIENTATION_PORTRAIT;
        final float dp = getResources().getDisplayMetrics().density;
        View panel = findViewById(R.id.og_panel);
        android.view.ViewGroup.MarginLayoutParams p = (android.view.ViewGroup.MarginLayoutParams) panel.getLayoutParams();
        p.width = Math.round((portrait ? Math.min(460, config.screenWidthDp - 145) : 460) * dp);
        p.setMarginStart(Math.round((portrait ? 20 : 40) * dp));
        panel.setLayoutParams(p);
        primary.setMinWidth(Math.round((portrait ? 120 : 200) * dp));
        primary.setMinimumWidth(primary.getMinWidth());
    }

    @Override
    protected void onResume() {
        super.onResume();
        launching = false;
        if (applyGameLanguage()) return;
        findViewById(R.id.og_root).setAlpha(1.f);
        hideSystemBars();
        refreshLibrary(false);
        Updates.check(this);
        askInstallPermission();
        offerReport();
        handler.post(tick);
    }

    /**
     * A German, Polish or Russian game shows the launcher in its language too, so a player of a Russian game sees
     * a Russian launcher on an English phone. The engine records the language in the game's Gothic.ini (MenuRoot).
     * Other games leave the phone's language. A language picked with the language button overrides both.
     * Returns true when the launcher restarts in another language.
     */
    private boolean applyGameLanguage() {
        String forced = prefs.getString("launcher_language", "");
        if (!forced.isEmpty()) {
            LocaleListCompat want = LocaleListCompat.forLanguageTags(forced);
            if (want.equals(AppCompatDelegate.getApplicationLocales())) return false;
            AppCompatDelegate.setApplicationLocales(want);
            return true;
        }
        File root = Library.root(this);
        Library.Game last = Library.byFolder(prefs.getString("last_game", ""));
        String lang = root != null && last != null ? GameFiles.iniValue(new File(Library.user(root, last), "Gothic.ini"), "INTERNAL", "uiLanguage") : null;
        boolean translated = "de".equals(lang) || "pl".equals(lang) || "ru".equals(lang);
        LocaleListCompat want = translated ? LocaleListCompat.forLanguageTags(lang) : LocaleListCompat.getEmptyLocaleList();
        if (want.equals(AppCompatDelegate.getApplicationLocales())) return false;
        AppCompatDelegate.setApplicationLocales(want);
        return true;
    }

    @Override
    protected void onPause() {
        handler.removeCallbacks(tick);
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) hideSystemBars();
    }

    private void hideSystemBars() {
        WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        WindowInsetsControllerCompat bars = WindowCompat.getInsetsController(getWindow(), getWindow().getDecorView());
        bars.setSystemBarsBehavior(WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        bars.hide(WindowInsetsCompat.Type.systemBars());
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (importing && !Importer.running) {
                importing = false;
                if (Importer.error != null) message(Importer.error);
                else if (Importer.installers != null) chooseInstaller();
                else if (Importer.imported != null) {
                    select(indexOf(Importer.imported));
                    offerDeleteArchive(Library.byFolder(Importer.imported), Importer.source);
                }
            }
            File apk = Updates.ready;
            if (apk != null) {
                Updates.ready = null;
                startActivity(Updates.installIntent(LauncherActivity.this, apk));
            }
            if (Updates.error != null) {
                message(Updates.error);
                Updates.error = null;
            }
            String error = refreshError;
            if (error != null) {
                refreshError = null;
                Toast.makeText(LauncherActivity.this, error, Toast.LENGTH_LONG).show();
            }
            render();
            showNotice();
            handler.postDelayed(this, 500);
        }
    };

    private Library.Game game() {
        return Library.GAMES[selected];
    }

    private static int indexOf(String folder) {
        for (int i = 0; i < Library.GAMES.length; ++i) {
            if (Library.GAMES[i].folder.equals(folder)) return i;
        }
        return 1;
    }

    private void select(int index) {
        if (index == selected) return;
        selected = index;
        prefs.edit().putString("selected", game().folder).apply();
        showGame();
    }

    /** Art of the selected game; the title stands in until the logo arrives. */
    private void showGame() {
        final Library.Game game = game();
        heroImage = null;
        hero.setImageDrawable(null);
        logo.setImageDrawable(null);
        logo.setVisibility(View.GONE);
        logo.setContentDescription(game.title);
        title.setText(game.title);
        title.setVisibility(View.VISIBLE);
        Art.load(this, game.appId, Art.HERO, bitmap -> {
            if (game != game()) return;
            heroImage = bitmap;
            hero.setImageBitmap(bitmap);
            alignHero();
        });
        Art.load(this, game.appId, Art.LOGO, bitmap -> {
            if (game != game()) return;
            logo.setImageBitmap(bitmap);
            logo.setVisibility(View.VISIBLE);
            title.setVisibility(View.GONE);
        });
        for (int i = 0; i < covers.length; ++i) {
            covers[i].setBackground(i == selected ? ContextCompat.getDrawable(this, R.drawable.og_cover_ring) : null);
            covers[i].setAlpha(i == selected ? 1.f : 0.5f);
            covers[i].setSelected(i == selected);
        }
        render();
    }

    /** Fills the height and keeps the right side, where Steam banners put their characters. */
    private void alignHero() {
        if (heroImage == null || hero.getWidth() == 0 || hero.getHeight() == 0) return;
        float scale = Math.max((float) hero.getWidth() / heroImage.getWidth(), (float) hero.getHeight() / heroImage.getHeight());
        Matrix m = new Matrix();
        m.setScale(scale, scale);
        m.postTranslate(hero.getWidth() - heroImage.getWidth() * scale, (hero.getHeight() - heroImage.getHeight() * scale) / 2);
        hero.setImageMatrix(m);
    }

    private static boolean steamAvailable() {
        return Build.VERSION.SDK_INT >= 26;
    }

    // While render() runs, a button it hides can push focus onto a cover; that must not switch the game
    private boolean rendering;
    private boolean leavingTouchMode;
    // The gamepad used last, so the button screen opens with its labels
    private int lastPad = -1;
    private boolean menuFromGamepad;

    private void render() {
        rendering = true;
        try {
            implRender();
        } finally {
            rendering = false;
        }
    }

    private void implRender() {
        final Library.Game game = game();
        final File root = Library.root(this);
        final String user = store.name();
        final boolean signedIn = steamAvailable() && user != null;

        account.setVisibility(signedIn ? View.VISIBLE : View.GONE);
        Updates.Release newer = Updates.available(this);
        update.setVisibility(newer != null || Updates.downloading ? View.VISIBLE : View.GONE);
        if (Updates.downloading) setText(update, getString(R.string.og_update_downloading, Updates.percent));
        else if (newer != null) setText(update, getString(R.string.og_update_to, newer.version));
        if (signedIn) {
            setText(accountName, user);
            setText(accountInitial, user.substring(0, 1).toUpperCase(Locale.ROOT));
            showAvatar(store.avatar());
        }

        status.setTextColor(ContextCompat.getColor(this, R.color.og_muted));
        progress.setVisibility(View.GONE);
        // Decided once per pass: hiding the focused button even briefly sends gamepad focus back to the first cover
        boolean moreVisible = false;
        Downloads.State d = Downloads.get(game);

        if (root == null) {
            setText(status, getString(R.string.og_storage_unavailable));
            actions(0, null, 0, null, 0, null);
        } else if (Importer.running) {
            importing = true;
            setText(status, getString(R.string.og_importing, Importer.percent));
            showProgress(Importer.percent / 100.f);
            actions(0, null, 0, null, 0, null);
        } else if (Library.installed(root, game)) {
            setText(status, Library.classic(root, game) ? getString(R.string.og_installed) + " · " + getString(R.string.og_edition_classic) : getString(R.string.og_installed));
            moreVisible = true;
            actions(R.string.og_play, this::play, 0, null, 0, null);
        } else if (d != null && d.active()) {
            if (d.queued) {
                setText(status, getString(R.string.og_queued));
            } else {
                setText(status, d.total > 0 ? getString(R.string.og_downloading_progress, d.describe()) : d.status);
                showProgress(d.total > 0 ? d.fraction() : -1);
            }
            actions(0, null, R.string.og_pause, () -> DownloadService.pause(this, game), R.string.og_cancel, () -> DownloadService.cancel(this, game));
        } else if (d != null && d.error != null) {
            setText(status, d.error);
            status.setTextColor(ContextCompat.getColor(this, R.color.og_error));
            actions(signedIn ? R.string.og_retry : 0, () -> startDownload(game, d.language), 0, null, R.string.og_import, this::pickArchive);
        } else if (Library.staging(root, game).isDirectory()) {
            setText(status, getString(R.string.og_paused));
            actions(signedIn ? R.string.og_resume : 0, () -> startDownload(game, prefs.getString("language_" + game.appId, "")),
                    0, null, R.string.og_cancel, () -> DownloadService.cancel(this, game));
        } else if (signedIn) {
            Set<Integer> owned = store.owned();
            if (owned == null && libraryFailed && !refreshing) {
                setText(status, getString(R.string.og_library_failed));
                status.setTextColor(ContextCompat.getColor(this, R.color.og_error));
                actions(R.string.og_retry, () -> refreshLibrary(true), 0, null, R.string.og_import, this::pickArchive);
            } else if (owned == null) {
                setText(status, getString(R.string.og_checking_library));
                actions(0, null, 0, null, R.string.og_import, this::pickArchive);
            } else if (owned.contains(game.appId) || game.free) {
                setText(status, getString(owned.contains(game.appId) ? R.string.og_in_library : R.string.og_free_on_steam));
                actions(R.string.og_download, this::download, 0, null, R.string.og_import, this::pickArchive);
            } else {
                setText(status, getString(R.string.og_not_owned));
                actions(R.string.og_import, this::pickArchive, R.string.og_view_on_steam, this::openStore, 0, null);
            }
        } else {
            setText(status, getString(steamAvailable() ? R.string.og_not_on_device : R.string.og_not_on_device_no_steam));
            actions(R.string.og_import, this::pickArchive, steamAvailable() ? R.string.og_sign_in_steam : 0, this::signIn, 0, null);
        }
        // Saves outlive the game files, so their backup stays reachable after uninstalling
        if (root != null && !Importer.running && (d == null || !d.active()) && !Backups.files(Library.user(root, game)).isEmpty()) {
            moreVisible = true;
        }
        // Hand a gamepad's focus to a remaining button first, or hiding ⋯ would send it off to the covers
        if (!moreVisible && more.hasFocus()) {
            for (Button b : new Button[] {primary, secondary, plain}) {
                if (b.getVisibility() == View.VISIBLE) {
                    b.requestFocus();
                    break;
                }
            }
        }
        more.setVisibility(moreVisible ? View.VISIBLE : View.GONE);
        // The header offers sign-in only where the game itself does not
        boolean cardSignIn = secondary.getVisibility() == View.VISIBLE && getString(R.string.og_sign_in_steam).contentEquals(secondary.getText());
        signIn.setVisibility(steamAvailable() && !signedIn && !cardSignIn ? View.VISIBLE : View.GONE);

        if (sheetDim.getVisibility() == View.VISIBLE && languages.getChildCount() == 0) fillLanguages();
    }

    /** The Steam avatar over the initial, which stays while it loads or when there is none. */
    private void showAvatar(final String url) {
        if (url == null ? shownAvatar == null : url.equals(shownAvatar)) return;
        shownAvatar = url;
        accountAvatar.setVisibility(View.GONE);
        if (url == null) return;
        Art.load(this, "avatar_" + url.substring(url.lastIndexOf('/') + 1), url, bitmap -> {
            if (!url.equals(shownAvatar)) return;
            accountAvatar.setImageBitmap(bitmap);
            accountAvatar.setVisibility(View.VISIBLE);
        });
    }

    private void showProgress(float fraction) {
        progress.setVisibility(View.VISIBLE);
        progress.setIndeterminate(fraction < 0);
        if (fraction >= 0) progress.setProgress(Math.round(fraction * 1000));
    }

    private void actions(int primaryText, Runnable primaryAction, int secondaryText, Runnable secondaryAction, int plainText, Runnable plainAction) {
        Button[] buttons = {primary, secondary, plain};
        int[] texts = {primaryText, secondaryText, plainText};
        Runnable[] runs = {primaryAction, secondaryAction, plainAction};
        // Show the remaining buttons first and move a gamepad's focus onto one of them, then hide the rest,
        // so hiding the focused button does not send focus off to the covers
        Button kept = null;
        for (int i = 0; i < buttons.length; ++i) {
            if (texts[i] == 0) continue;
            action(buttons[i], texts[i], runs[i]);
            if (kept == null) kept = buttons[i];
        }
        // Right from a cover goes to the game's buttons; by position the top cover would reach the account button instead
        for (View cover : covers) cover.setNextFocusRightId(kept != null ? kept.getId() : View.NO_ID);
        for (int i = 0; i < buttons.length; ++i) {
            if (texts[i] != 0) continue;
            if (buttons[i].hasFocus() && kept != null) kept.requestFocus();
            action(buttons[i], 0, null);
        }
    }

    private static void action(Button button, int text, Runnable run) {
        button.setVisibility(text == 0 ? View.GONE : View.VISIBLE);
        if (text == 0) return;
        String label = button.getResources().getString(text);
        if (!label.contentEquals(button.getText())) button.setText(label);
        button.setOnClickListener(v -> run.run());
    }

    private static void setText(TextView view, String text) {
        if (!text.contentEquals(view.getText())) view.setText(text);
    }

    private void play() {
        File root = Library.root(this);
        if (root == null || launching || warnUnsupported(this::play)) return;
        if (!GameFiles.damaged(new File(root, game().folder)).isEmpty()) {
            askRepair(game());
            return;
        }
        if (warnNoMusic()) return;
        // A game starting for the first time takes its buttons from the game played before it
        Library.Game previous = Library.byFolder(prefs.getString("last_game", ""));
        prefs.edit().putString("last_game", game().folder).apply();
        ControllerSetup.seed(this, root, game(), previous);
        // The engine reads the folder name and the command-line options at start, see InstallDetect::androidGame and androidArgs
        try {
            GameFiles.ensureScriptsFolder(new File(root, game().folder));
        } catch (IOException e) {
            message(e.getMessage());
            return;
        }
        String args = launchArgs;
        if (Library.classic(root, game())) {
            try {
                args = ("-game:" + GameFiles.classicIni(new File(root, game().folder)) + " " + args).trim();
            } catch (IOException e) {
                message(e.getMessage());
                return;
            }
        }
        try (FileOutputStream out = new FileOutputStream(new File(root, "game.txt"))) {
            out.write((game().folder + "\n" + args + "\n" + Library.userFolder(root, game()) + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            message(e.getMessage());
            return;
        }
        launchArgs = "";
        // Fade to dark and open the game without a slide: its window stays empty until the engine draws the first frame,
        // and whatever shows through until then should be dark rather than the library
        launching = true;
        findViewById(R.id.og_root).animate().alpha(0.f).setDuration(180).withEndAction(() ->
                startActivity(new Intent(this, org.tempest.TempestNativeActivity.class), ActivityOptions.makeCustomAnimation(this, 0, 0).toBundle()))
                .start();
    }

    /** Once per game: a copy without the music runs silent, which looks like a bug of the game. */
    private boolean warnNoMusic() {
        final Library.Game game = game();
        final String key = "no_music_ok_" + game.folder;
        File root = Library.root(this);
        if (game.folder.equals("Archolos") || root == null || prefs.getBoolean(key, false) ||
                GameFiles.musicFiles(new File(root, game.folder)) > 0) return false;
        new FocusDialog(this)
                .setTitle(getString(R.string.og_no_music_title, game.title))
                .setMessage(R.string.og_no_music_body)
                .setPositiveButton(R.string.og_play, (d, which) -> {
                    prefs.edit().putBoolean(key, true).apply();
                    play();
                })
                .setNegativeButton(R.string.og_cancel, null)
                .show();
        return true;
    }

    private void askRepair(Library.Game game) {
        boolean steam = steamAvailable() && store.account() != null;
        AlertDialog.Builder dialog = new FocusDialog(this)
                .setTitle(getString(R.string.og_damaged_title, game.title))
                .setMessage(steam ? R.string.og_damaged_repair : R.string.og_damaged_reimport)
                .setNegativeButton(R.string.og_cancel, null);
        if (steam) dialog.setPositiveButton(R.string.og_repair, (d, which) -> repair(game));
        dialog.show();
    }

    /** Puts the game back into its download folder: DepotDownloader then checks every file and fetches only the damaged parts. */
    private void repair(Library.Game game) {
        File root = Library.root(this);
        if (root == null) return;
        File staging = Library.staging(root, game);
        if (staging.exists() || !new File(root, game.folder).renameTo(staging)) {
            message(getString(R.string.og_err_move_game));
            return;
        }
        startDownload(game, prefs.getString("language_" + game.appId, "english"));
    }

    private void pickArchive() {
        String[] sources = {getString(R.string.og_import_from_zip), getString(R.string.og_import_from_folder)};
        new FocusDialog(this)
                .setTitle(R.string.og_import)
                .setItems(sources, (d, which) -> {
                    try {
                        if (which == 0)
                            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_ARCHIVE);
                        else
                            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
                    } catch (android.content.ActivityNotFoundException e) {
                        // Some TV and Go builds ship without the system file picker
                        message(getString(R.string.og_err_no_picker));
                    }
                })
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    private void chooseInstaller() {
        String[] names = Importer.installers.toArray(new String[0]);
        Importer.installers = null;
        new FocusDialog(this)
                .setTitle(R.string.og_import_choose_installer)
                .setItems(names, (d, which) -> {
                    Importer.install(this, names[which]);
                    importing = true;
                })
                .setNegativeButton(R.string.og_cancel, (d, which) -> Importer.cancelChoice(this))
                .setOnCancelListener(d -> Importer.cancelChoice(this))
                .show();
    }

    private void openStore() {
        startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://store.steampowered.com/app/" + game().appId + "/")));
    }

    private void signIn() {
        if (steamAvailable()) startActivityForResult(new Intent(this, SignInActivity.class), SIGN_IN);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if ((request == PICK_ARCHIVE || request == PICK_FOLDER) && result == RESULT_OK && data != null && data.getData() != null) {
            Importer.start(this, data.getData(), request == PICK_FOLDER);
            importing = true;
        } else if (request == SIGN_IN && result == RESULT_OK) {
            refreshed = SystemClock.uptimeMillis();
        } else if (request == BACKUP && result == RESULT_OK && data != null && data.getData() != null && pending != null) {
            writeBackup(pending, data.getData());
        } else if (request == RESTORE && result == RESULT_OK && data != null && data.getData() != null && pending != null) {
            confirmRestore(pending, data.getData());
        } else if (request == PICK_SHOTS && result == RESULT_OK && data != null && shotsPicked != null) {
            List<Uri> picked = new java.util.ArrayList<>();
            if (data.getClipData() != null) {
                for (int i = 0; i < data.getClipData().getItemCount() && picked.size() < Reports.MAX_SHOTS; ++i)
                    picked.add(data.getClipData().getItemAt(i).getUri());
            } else if (data.getData() != null) {
                picked.add(data.getData());
            }
            // Too long a video would only fail after the report is sent, so it is turned away right here
            if (picked.removeIf(u -> Reports.isVideo(this, u) && Reports.size(this, u) > Reports.MAX_VIDEO)) {
                message(getString(R.string.og_report_video_too_large));
            }
            if (!picked.isEmpty()) shotsPicked.accept(picked);
        }
        render();
    }

    private void backup() {
        File root = Library.root(this);
        if (root == null || Backups.files(Library.user(root, game())).isEmpty()) {
            Toast.makeText(this, R.string.og_nothing_to_back_up, Toast.LENGTH_LONG).show();
            return;
        }
        pending = game();
        String date = new SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(new Date());
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip")
                .putExtra(Intent.EXTRA_TITLE, "OpenGothic " + (Library.classic(root, pending) ? "Gothic II Classic" : pending.name) + " saves " + date + ".zip");
        startActivityForResult(intent, BACKUP);
    }

    private void restore() {
        pending = game();
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), RESTORE);
    }

    private void writeBackup(final Library.Game game, final Uri uri) {
        final File root = Library.root(this);
        if (root == null) return;
        new Thread(() -> {
            try (OutputStream out = getContentResolver().openOutputStream(uri)) {
                if (out == null) throw new IOException(getString(R.string.og_err_write_backup));
                // Tagged with the saves folder, so a Classic backup is not restored into Night of the Raven
                int count = Backups.write(Library.user(root, game), Library.userFolder(root, game), out);
                handler.post(() -> Toast.makeText(this, getString(R.string.og_backup_done, count), Toast.LENGTH_LONG).show());
            } catch (IOException | RuntimeException e) {
                try {
                    DocumentsContract.deleteDocument(getContentResolver(), uri);
                } catch (Exception ignored) {
                    // The provider keeps the empty file
                }
                handler.post(() -> message(e.getMessage()));
            }
        }, "save-backup").start();
    }

    /** The imported ZIP is no longer needed, but it is the player's file, so they decide. */
    private void offerDeleteArchive(Library.Game game, Uri uri) {
        if (game == null || uri == null) return;
        String name;
        long size;
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE, DocumentsContract.Document.COLUMN_FLAGS}, null, null, null)) {
            if (c == null || !c.moveToFirst() || (c.getInt(2) & DocumentsContract.Document.FLAG_SUPPORTS_DELETE) == 0) return;
            name = c.getString(0);
            size = c.getLong(1);
        } catch (RuntimeException e) {
            return;
        }
        new FocusDialog(this)
                .setTitle(R.string.og_import_delete_title)
                .setMessage(getString(R.string.og_import_delete_body, game.title, name, Formatter.formatShortFileSize(this, size)))
                .setPositiveButton(R.string.og_delete, (dialog, which) -> {
                    try {
                        if (DocumentsContract.deleteDocument(getContentResolver(), uri)) return;
                    } catch (Exception ignored) {
                        // Shown below like a refusal
                    }
                    Toast.makeText(this, R.string.og_err_delete_zip, Toast.LENGTH_LONG).show();
                })
                .setNegativeButton(R.string.og_keep, null)
                .show();
    }

    /** The game the saves belong to; Gothic II without the addon keeps its own saves. */
    private String savesTitle(File root, Library.Game game) {
        return Library.classic(root, game) ? getString(R.string.og_edition_classic) : game.title;
    }

    private void confirmRestore(final Library.Game game, final Uri uri) {
        new FocusDialog(this)
                .setTitle(getString(R.string.og_restore_title, savesTitle(Library.root(this), game)))
                .setMessage(R.string.og_restore_body)
                .setPositiveButton(R.string.og_restore_button, (dialog, which) -> {
                    final File root = Library.root(this);
                    if (root == null) return;
                    new Thread(() -> {
                        try (InputStream in = getContentResolver().openInputStream(uri)) {
                            if (in == null) throw new IOException(getString(R.string.og_err_open_backup));
                            int count = Backups.restore(in, Library.user(root, game), Library.userFolder(root, game));
                            handler.post(() -> Toast.makeText(this, getString(R.string.og_restore_done, count), Toast.LENGTH_LONG).show());
                        } catch (Backups.OtherGame e) {
                            Library.Game owner = Library.byFolder(e.folder);
                            String from = "Gothic2Classic".equals(e.folder) ? getString(R.string.og_edition_classic) : owner != null ? owner.title : e.folder;
                            handler.post(() -> message(getString(R.string.og_backup_other_game, from, savesTitle(root, game))));
                        } catch (IOException | RuntimeException e) {
                            handler.post(() -> message(e.getMessage()));
                        }
                    }, "save-restore").start();
                })
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    private void download() {
        if (warnUnsupported(this::download)) return;
        Map<String, Long> sizes = store.languages(game().appId);
        if (sizes.size() == 1) {
            startDownload(game(), sizes.keySet().iterator().next());
            return;
        }
        // Unknown languages arrive with the library refresh and fill the panel
        if (sizes.isEmpty()) refreshLibrary(true);
        openSheet();
    }

    private void startDownload(Library.Game game, String language) {
        if (!steamAvailable()) return;
        if (Build.VERSION.SDK_INT >= 33 && ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 3);
        }
        prefs.edit().putString("language_" + game.appId, language).apply();
        DownloadService.start(this, game, language);
        render();
    }

    private void openSheet() {
        setText(sheetTitle, getString(R.string.og_download_title, game().name));
        languages.removeAllViews();
        fillLanguages();
        sheetDim.setVisibility(View.VISIBLE);
        closeSheet.setEnabled(true);
    }

    private void closeSheet() {
        sheetDim.setVisibility(View.GONE);
        closeSheet.setEnabled(false);
    }

    private void fillLanguages() {
        Map<String, Long> sizes = store.languages(game().appId);
        String preferred = sizes.containsKey(Library.phoneLanguage()) ? Library.phoneLanguage() : "english";
        float density = getResources().getDisplayMetrics().density;
        int checked = View.NO_ID;
        for (String language : sizes.keySet()) {
            RadioButton row = new RadioButton(this);
            row.setId(View.generateViewId());
            row.setTag(language);
            row.setText(Library.languageName(language));
            row.setTextSize(15);
            row.setTextColor(ContextCompat.getColor(this, R.color.og_text));
            row.setTypeface(ResourcesCompat.getFont(this, R.font.og_plex_regular));
            row.setBackgroundResource(R.drawable.og_language_row);
            row.setButtonTintList(ContextCompat.getColorStateList(this, R.color.og_text));
            row.setMinHeight(Math.round(48 * density));
            row.setPadding(Math.round(8 * density), 0, Math.round(12 * density), 0);
            languages.addView(row, new RadioGroup.LayoutParams(RadioGroup.LayoutParams.MATCH_PARENT, RadioGroup.LayoutParams.WRAP_CONTENT));
            addFocusRings(row);
            if (language.equals(preferred) || checked == View.NO_ID) checked = row.getId();
        }
        if (checked != View.NO_ID) languages.check(checked);
        updateSheetSize();
    }

    private void updateSheetSize() {
        View checked = languages.findViewById(languages.getCheckedRadioButtonId());
        File root = Library.root(this);
        if (checked == null || root == null) {
            setText(sheetSize, getString(R.string.og_checking_languages));
            sheetDownload.setEnabled(false);
            return;
        }
        Long size = store.languages(game().appId).get((String) checked.getTag());
        long needed = size == null ? 0 : size;
        long free = root.getUsableSpace();
        boolean fits = needed < free;
        setText(sheetSize, getString(fits ? R.string.og_needs_space : R.string.og_not_enough_space, Library.size(needed), Library.size(free)));
        sheetSize.setTextColor(ContextCompat.getColor(this, fits ? R.color.og_muted : R.color.og_error));
        sheetDownload.setEnabled(fits);
    }

    private boolean mayInstallUpdates() {
        return Build.VERSION.SDK_INT < 26 || getPackageManager().canRequestPackageInstalls();
    }

    private void openInstallPermission() {
        startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
    }

    /** Once, on the first start: updates install without a detour when they come. */
    private void askInstallPermission() {
        if (mayInstallUpdates() || prefs.getBoolean("askedInstall", false)) return;
        prefs.edit().putBoolean("askedInstall", true).apply();
        new FocusDialog(this)
                .setTitle(R.string.og_updates_title)
                .setMessage(R.string.og_updates_body)
                .setPositiveButton(R.string.og_allow, (dialog, which) -> openInstallPermission())
                .setNegativeButton(R.string.og_not_now, null)
                .show();
    }

    /** The notes of the last few releases, kept by hand in res/raw/og_whats_new.txt. */
    private void showWhatsNew() {
        String notes;
        try (InputStream in = getResources().openRawResource(R.raw.og_whats_new)) {
            java.io.ByteArrayOutputStream text = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) > 0; ) text.write(buf, 0, n);
            notes = text.toString(StandardCharsets.UTF_8.name()).trim();
        } catch (IOException e) {
            return;
        }
        new FocusDialog(this)
                .setTitle(R.string.og_whats_new)
                .setMessage(formatNotes(notes))
                .setPositiveButton(android.R.string.ok, null)
                .show();
    }

    /** Release notes as headed lists: version lines stand out and "- " lines become bullets. */
    private CharSequence formatNotes(String notes) {
        final SpannableStringBuilder out = new SpannableStringBuilder();
        final int accent = ContextCompat.getColor(this, R.color.og_accent);
        final int gap = Math.round(10 * getResources().getDisplayMetrics().density);
        for (String raw : notes.split("\n")) {
            final String line = raw.trim();
            if (line.isEmpty()) continue;
            if (out.length() > 0) out.append('\n');
            final int start = out.length();
            if (line.startsWith("- ")) {
                out.append(line.substring(2));
                out.setSpan(new BulletSpan(gap, accent), start, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            } else if (!line.matches("#*\\s*v?\\d+(\\.\\d+)+.*")) {
                out.append(line);
            } else {
                // A version heading, set off from the list above it
                if (start > 0) {
                    out.append('\n');
                    out.setSpan(new RelativeSizeSpan(0.6f), start, start + 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                }
                final int head = out.length();
                out.append(line.replaceFirst("^#+\\s*", ""));
                out.setSpan(new StyleSpan(Typeface.BOLD), head, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                out.setSpan(new ForegroundColorSpan(accent), head, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                out.setSpan(new RelativeSizeSpan(1.15f), head, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
        }
        return out;
    }

    private void showUpdate() {
        final Updates.Release release = Updates.available(this);
        if (release == null || Updates.downloading) return;
        new FocusDialog(this)
                .setTitle(getString(R.string.og_update_title, release.version))
                .setMessage(release.notes.isEmpty() ? getString(R.string.og_update_notes) : formatNotes(release.notes))
                .setPositiveButton(R.string.og_update, (dialog, which) -> startUpdate(release))
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    private void startUpdate(Updates.Release release) {
        // Declined on the first start: Android's page once more, then Update again
        if (!mayInstallUpdates()) {
            Toast.makeText(this, R.string.og_update_allow, Toast.LENGTH_LONG).show();
            openInstallPermission();
            return;
        }
        Updates.download(this, release);
        render();
    }

    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        android.view.InputDevice device = event.getDevice();
        if (device != null && device.supportsSource(android.view.InputDevice.SOURCE_GAMEPAD)) lastPad = device.getId();
        // LB and RB switch games wherever focus is, but not under the download sheet, which belongs to one game
        int key = event.getKeyCode();
        if (key == android.view.KeyEvent.KEYCODE_BUTTON_L1 || key == android.view.KeyEvent.KEYCODE_BUTTON_R1) {
            if (event.getAction() == android.view.KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0 && sheetDim.getVisibility() != View.VISIBLE) {
                int n = Library.GAMES.length;
                boolean onCover = false;
                for (View cover : covers) onCover |= cover.hasFocus();
                select((selected + (key == android.view.KeyEvent.KEYCODE_BUTTON_R1 ? 1 : n - 1)) % n);
                // A on the old cover would select its game again
                if (onCover) covers[selected].requestFocus();
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private void showMore(View anchor) {
        File root = Library.root(this);
        if (root == null) return;
        final float dp = getResources().getDisplayMetrics().density;
        final PopupWindow popup = new PopupWindow(this);

        // News first, then settings, your data, contact, and removal on its own
        List<LinearLayout> groups = new java.util.ArrayList<>();
        LinearLayout group = menuGroup(groups);
        addMenuRow(group, popup, R.drawable.og_ic_news, R.string.og_whats_new, R.color.og_muted, R.color.og_text, this::showWhatsNew);
        group = menuGroup(groups);
        addMenuRow(group, popup, R.drawable.og_ic_controls, R.string.og_controls, R.color.og_muted, R.color.og_text, () -> ControllerSetup.show(this, root, game(), lastPad, menuFromGamepad));
        if (Library.installed(root, game()) && "Archolos".equals(game().folder) && !voiceChoices().isEmpty())
            addMenuRow(group, popup, R.drawable.og_ic_voice, R.string.og_voices, R.color.og_muted, R.color.og_text, this::showVoices);
        if (Library.installed(root, game()) && "Gothic2".equals(game().folder) && !GameFiles.classicMods(new File(root, game().folder)).isEmpty())
            addMenuRow(group, popup, R.drawable.og_ic_edition, R.string.og_edition, R.color.og_muted, R.color.og_text, this::showEdition);
        group = menuGroup(groups);
        addMenuRow(group, popup, R.drawable.og_ic_backup, R.string.og_backup, R.color.og_muted, R.color.og_text, this::backup);
        addMenuRow(group, popup, R.drawable.og_ic_restore, R.string.og_restore, R.color.og_muted, R.color.og_text, this::restore);
        group = menuGroup(groups);
        addMenuRow(group, popup, R.drawable.og_ic_feedback, R.string.og_feedback, R.color.og_muted, R.color.og_text, () -> askReport(game(), null));
        addMenuRow(group, popup, R.drawable.og_ic_heart, R.string.og_donate, R.color.og_accent, R.color.og_text, this::showDonate);
        if (Library.installed(root, game())) {
            group = menuGroup(groups);
            addMenuRow(group, popup, R.drawable.og_ic_delete, R.string.og_uninstall, R.color.og_error, R.color.og_error, this::confirmUninstall);
        }

        // One column when it fits the screen's height, else the groups split into two columns so every item stays visible
        final View window = getWindow().getDecorView();
        final int gap = Math.round(8 * dp);
        int total = 0;
        int[] heights = new int[groups.size()];
        for (int i = 0; i < groups.size(); ++i) {
            groups.get(i).measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            heights[i] = groups.get(i).getMeasuredHeight();
            total += heights[i];
        }
        LinearLayout list = new LinearLayout(this);
        list.setBackgroundResource(R.drawable.og_menu);
        list.setPadding(0, Math.round(6 * dp), 0, Math.round(6 * dp));
        list.setOrientation(LinearLayout.VERTICAL);
        menuColumn(list, groups);
        list.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
        if (list.getMeasuredHeight() > window.getHeight() - 2 * gap) {
            list.removeAllViews();
            // The split that keeps the taller column shortest
            int split = 1, best = Integer.MAX_VALUE, upper = 0;
            for (int i = 1; i < groups.size(); ++i) {
                upper += heights[i - 1];
                int taller = Math.max(upper, total - upper);
                if (taller < best) {
                    best = taller;
                    split = i;
                }
            }
            list.setOrientation(LinearLayout.HORIZONTAL);
            LinearLayout left = new LinearLayout(this), right = new LinearLayout(this);
            left.setOrientation(LinearLayout.VERTICAL);
            right.setOrientation(LinearLayout.VERTICAL);
            menuColumn(left, groups.subList(0, split));
            menuColumn(right, groups.subList(split, groups.size()));
            // Fixed widths: a divider that fills its column would otherwise stretch the column to the whole screen
            left.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            right.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            list.addView(left, new LinearLayout.LayoutParams(left.getMeasuredWidth(), LinearLayout.LayoutParams.WRAP_CONTENT));
            View line = new View(this);
            line.setBackgroundColor(ContextCompat.getColor(this, R.color.og_border_soft));
            list.addView(line, new LinearLayout.LayoutParams(Math.max(1, Math.round(dp)), LinearLayout.LayoutParams.MATCH_PARENT));
            list.addView(right, new LinearLayout.LayoutParams(right.getMeasuredWidth(), LinearLayout.LayoutParams.WRAP_CONTENT));
        }

        popup.setContentView(list);
        popup.setBackgroundDrawable(null);
        popup.setFocusable(true);
        popup.setOutsideTouchable(true);
        popup.setElevation(8 * dp);
        popup.setWidth(LinearLayout.LayoutParams.WRAP_CONTENT);
        popup.setHeight(LinearLayout.LayoutParams.WRAP_CONTENT);
        list.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);

        // Beside the button, bottoms lined up, so it stays visible; above it when there is no room on the side (portrait)
        int[] at = new int[2];
        anchor.getLocationInWindow(at);
        int x = at[0] + anchor.getWidth() + gap;
        int y = at[1] + anchor.getHeight() - list.getMeasuredHeight();
        if (x + list.getMeasuredWidth() > window.getWidth()) {
            x = at[0];
            y = at[1] - list.getMeasuredHeight() - gap;
        }
        x = Math.max(gap, Math.min(x, window.getWidth() - list.getMeasuredWidth() - gap));
        popup.showAtLocation(anchor, android.view.Gravity.TOP | android.view.Gravity.START, x, Math.max(y, gap));
    }

    private void addMenuRow(LinearLayout list, PopupWindow popup, int icon, int text, int iconColor, int textColor, Runnable action) {
        final float dp = getResources().getDisplayMetrics().density;
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(Math.round(40 * dp));
        row.setPadding(Math.round(16 * dp), 0, Math.round(24 * dp), 0);
        row.setBackgroundResource(R.drawable.og_row);

        ImageView image = new ImageView(this);
        image.setImageResource(icon);
        image.setColorFilter(ContextCompat.getColor(this, iconColor));
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(Math.round(20 * dp), Math.round(20 * dp));
        size.setMarginEnd(Math.round(14 * dp));
        row.addView(image, size);

        TextView label = new TextView(this);
        label.setText(text);
        label.setTextSize(15);
        label.setTextColor(ContextCompat.getColor(this, textColor));
        label.setTypeface(ResourcesCompat.getFont(this, R.font.og_plex_regular));
        row.addView(label);

        row.setOnKeyListener((v, code, event) -> {
            android.view.InputDevice device = event.getDevice();
            if (device != null && device.supportsSource(android.view.InputDevice.SOURCE_GAMEPAD)) lastPad = device.getId();
            return false;
        });
        row.setOnClickListener(v -> {
            menuFromGamepad = !v.isInTouchMode();
            popup.dismiss();
            action.run();
        });
        row.setFocusable(true);
        addFocusRings(row);
        list.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
    }

    /** Outlines whatever a gamepad or keyboard focuses: the launcher's own backgrounds have no focused look. */
    static void addFocusRings(View view) {
        addFocusRings(view, false);
    }

    /** With clickable true, views that react to a tap but cannot take focus become reachable with a gamepad too. */
    static void addFocusRings(View view, boolean clickable) {
        if (clickable && view.isClickable() && !view.isFocusable()) view.setFocusable(true);
        // Lists and scrolling panes draw their own selection, a radio button or switch without padding has its own
        // focus circle, and a text field focused by a tap shows its own focused look; a ring would frame the pane,
        // cut through the label or sit on the field
        boolean own = view instanceof android.widget.AbsListView || view instanceof android.widget.ScrollView
                || view instanceof androidx.core.widget.NestedScrollView || view.isFocusableInTouchMode()
                || (view instanceof android.widget.CompoundButton && view.getPaddingLeft() == 0);
        if (!own && view.isFocusable() && view.getForeground() == null)
            view.setForeground(ContextCompat.getDrawable(view.getContext(), R.drawable.og_focus));
        if (view instanceof android.view.ViewGroup) {
            android.view.ViewGroup group = (android.view.ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) addFocusRings(group.getChildAt(i), clickable);
        }
    }

    private LinearLayout menuGroup(List<LinearLayout> groups) {
        LinearLayout group = new LinearLayout(this);
        group.setOrientation(LinearLayout.VERTICAL);
        groups.add(group);
        return group;
    }

    private void menuColumn(LinearLayout column, List<LinearLayout> groups) {
        for (int i = 0; i < groups.size(); ++i) {
            if (i > 0) addMenuDivider(column);
            column.addView(groups.get(i), new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        }
    }

    private void addMenuDivider(LinearLayout list) {
        final float dp = getResources().getDisplayMetrics().density;
        View line = new View(this);
        line.setBackgroundColor(ContextCompat.getColor(this, R.color.og_border_soft));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, Math.round(dp)));
        lp.setMargins(Math.round(16 * dp), Math.round(4 * dp), Math.round(16 * dp), Math.round(4 * dp));
        list.addView(line, lp);
    }

    /** After the game closed by itself, offers to send a report to the developer. */
    private void offerReport() {
        if (Build.VERSION.SDK_INT < 30) return;
        List<ApplicationExitInfo> exits = Reports.gameExits(this);
        if (exits.isEmpty()) return;
        ApplicationExitInfo last = exits.get(0);
        if (last.getTimestamp() <= prefs.getLong("reported_exit", 0)) return;
        prefs.edit().putLong("reported_exit", last.getTimestamp()).apply();
        File root = Library.root(this);
        final Library.Game game = root == null ? null : Reports.lastPlayed(root);
        int problem = Reports.problem(last);
        if (game == null || problem == 0) return;
        askReport(game, getString(problem, game.name));
    }

    /**
     * Asks what happened and sends the report. The problem is null when the player opened it from the menu,
     * which also offers sending a suggestion: only its text and the phone summary, without the logs.
     */
    private void askReport(final Library.Game game, final String problem) {
        final EditText note = new EditText(this);
        note.setHint(R.string.og_report_hint);
        note.setFilters(new InputFilter[] {new InputFilter.LengthFilter(2000)});
        // Long text scrolls inside the field instead of pushing the dialog off the screen
        note.setMaxLines(5);
        note.setVerticalScrollBarEnabled(true);
        final RadioGroup kind = new RadioGroup(this);
        kind.setOrientation(RadioGroup.HORIZONTAL);
        final RadioButton bug = new RadioButton(this);
        bug.setId(View.generateViewId());
        bug.setText(R.string.og_feedback_problem);
        final RadioButton idea = new RadioButton(this);
        idea.setId(View.generateViewId());
        idea.setText(R.string.og_feedback_suggestion);
        RadioGroup.LayoutParams gap = new RadioGroup.LayoutParams(RadioGroup.LayoutParams.WRAP_CONTENT, RadioGroup.LayoutParams.WRAP_CONTENT);
        gap.setMarginEnd(Math.round(24 * getResources().getDisplayMetrics().density));
        kind.addView(bug, gap);
        kind.addView(idea);
        kind.check(bug.getId());
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        if (problem == null) page.addView(kind);
        page.addView(note);
        // A save lets the developer stand where the problem happened
        final List<File> saves = Reports.saves(this, game);
        final File[] attached = {null};
        final LinearLayout save = new LinearLayout(this);
        save.setPadding(0, Math.round(8 * getResources().getDisplayMetrics().density), 0, 0);
        final Runnable showSave = new Runnable() {
            @Override public void run() {
                save.removeAllViews();
                LinearLayout row = saveRow(attached[0]);
                // The dialog page is already inset; line the row up with the text field above
                row.setPaddingRelative(Math.round(4 * getResources().getDisplayMetrics().density), row.getPaddingTop(), 0, row.getPaddingBottom());
                row.setOnClickListener(v -> pickSave(saves, f -> { attached[0] = f; run(); }));
                if (attached[0] != null) {
                    ImageView clear = new ImageView(LauncherActivity.this);
                    clear.setImageResource(R.drawable.og_ic_close);
                    clear.setColorFilter(ContextCompat.getColor(LauncherActivity.this, R.color.og_muted));
                    int box = Math.round(36 * getResources().getDisplayMetrics().density);
                    clear.setPadding(box / 4, box / 4, box / 4, box / 4);
                    clear.setOnClickListener(v -> { attached[0] = null; run(); });
                    row.addView(clear, new LinearLayout.LayoutParams(box, box));
                }
                save.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
                addFocusRings(save, true);
            }
        };
        showSave.run();
        if (!saves.isEmpty()) page.addView(save);
        // Screenshots show what the text cannot, like how it looks next to how it should look
        final List<Uri> shots = new java.util.ArrayList<>();
        final LinearLayout shotsBox = new LinearLayout(this);
        final Runnable showShots = new Runnable() {
            @Override public void run() {
                shotsBox.removeAllViews();
                LinearLayout row = shotsRow(shots);
                row.setPaddingRelative(Math.round(4 * getResources().getDisplayMetrics().density), row.getPaddingTop(), 0, row.getPaddingBottom());
                row.setOnClickListener(v -> pickShots(picked -> { shots.clear(); shots.addAll(picked); run(); }));
                if (!shots.isEmpty()) {
                    ImageView clear = new ImageView(LauncherActivity.this);
                    clear.setImageResource(R.drawable.og_ic_close);
                    clear.setColorFilter(ContextCompat.getColor(LauncherActivity.this, R.color.og_muted));
                    int box = Math.round(36 * getResources().getDisplayMetrics().density);
                    clear.setPadding(box / 4, box / 4, box / 4, box / 4);
                    clear.setOnClickListener(v -> { shots.clear(); run(); });
                    row.addView(clear, new LinearLayout.LayoutParams(box, box));
                }
                shotsBox.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
                addFocusRings(shotsBox, true);
            }
        };
        showShots.run();
        page.addView(shotsBox);
        final AlertDialog dialog = new FocusDialog(this)
                .setTitle(problem != null ? problem : getString(R.string.og_feedback))
                .setMessage(R.string.og_report_body)
                .setPositiveButton(R.string.og_report_send, (d, which) -> {
                    boolean suggestion = kind.getCheckedRadioButtonId() == idea.getId();
                    Updates.Release newer = suggestion ? null : Updates.available(this);
                    if (newer != null) {
                        if (!Updates.downloading) startUpdate(newer);
                        return;
                    }
                    sendReport(game, problem, note.getText().toString().trim(), suggestion, attached[0], new java.util.ArrayList<>(shots));
                })
                .setNegativeButton(R.string.og_cancel, null)
                .create();
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        // On a short landscape screen even that can be too tall, so the whole page scrolls too
        ScrollView scroll = new ScrollView(this);
        scroll.addView(page);
        dialog.setView(scroll, pad, 0, pad, 0);
        // Typing is easier in portrait, so the screen follows the phone until the dialog closes
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
        dialog.setOnDismissListener(d -> {
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
            shotsPicked = null;
        });
        dialog.show();
        // A suggestion needs its text; a problem report is useful from the logs alone.
        // An outdated launcher updates instead of reporting a problem, which is often fixed already; suggestions go from any version.
        final Runnable update = () -> {
            boolean suggestion = kind.getCheckedRadioButtonId() == idea.getId();
            Updates.Release newer = suggestion ? null : Updates.available(this);
            dialog.setMessage(newer != null ? getString(R.string.og_report_update_body, newer.version)
                    : getString(suggestion ? R.string.og_suggestion_body : R.string.og_report_body));
            note.setHint(suggestion ? R.string.og_suggestion_hint : R.string.og_report_hint);
            final int fields = newer != null ? View.GONE : View.VISIBLE;
            note.setVisibility(fields);
            save.setVisibility(fields);
            shotsBox.setVisibility(fields);
            Button send = dialog.getButton(AlertDialog.BUTTON_POSITIVE);
            send.setText(newer != null ? R.string.og_update : suggestion ? R.string.og_suggestion_send : R.string.og_report_send);
            send.setEnabled(!suggestion || note.getText().toString().trim().length() > 0);
            // The dialog theme does not dim a disabled button by itself
            send.setAlpha(send.isEnabled() ? 1f : 0.4f);
        };
        kind.setOnCheckedChangeListener((group, id) -> update.run());
        note.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable s) { update.run(); }
        });
        update.run();
    }

    /** The system's photo picker, for up to Reports.MAX_SHOTS screenshots or videos. */
    private void pickShots(java.util.function.Consumer<List<Uri>> picked) {
        shotsPicked = picked;
        Intent intent;
        if (Build.VERSION.SDK_INT >= 33) {
            intent = new Intent(android.provider.MediaStore.ACTION_PICK_IMAGES)
                    .putExtra(android.provider.MediaStore.EXTRA_PICK_IMAGES_MAX, Reports.MAX_SHOTS);
        } else {
            intent = new Intent(Intent.ACTION_GET_CONTENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                    .putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"image/*", "video/*"})
                    .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        }
        startActivityForResult(intent, PICK_SHOTS);
    }

    /** Thumbnails of the picked screenshots; without any, the prompt to attach some. */
    private LinearLayout shotsRow(List<Uri> shots) {
        final float dp = getResources().getDisplayMetrics().density;
        LinearLayout row = new LinearLayout(this);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(Math.round(56 * dp));
        row.setPadding(Math.round(20 * dp), Math.round(6 * dp), Math.round(12 * dp), Math.round(6 * dp));
        row.setBackgroundResource(R.drawable.og_row);

        if (shots.isEmpty()) {
            ImageView icon = new ImageView(this);
            icon.setImageResource(R.drawable.og_ic_image);
            icon.setColorFilter(ContextCompat.getColor(this, R.color.og_muted));
            LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(Math.round(20 * dp), Math.round(20 * dp));
            size.setMarginEnd(Math.round(14 * dp));
            row.addView(icon, size);
        } else {
            for (final Uri shot : shots) {
                final ImageView image = new ImageView(this);
                image.setScaleType(ImageView.ScaleType.CENTER_CROP);
                image.setBackgroundColor(ContextCompat.getColor(this, R.color.og_surface));
                LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(Math.round(48 * dp), Math.round(36 * dp));
                size.setMarginEnd(Math.round(6 * dp));
                row.addView(image, size);
                final int width = size.width;
                new Thread(() -> {
                    Bitmap preview = Reports.imagePreview(this, shot, width);
                    if (preview != null) handler.post(() -> image.setImageBitmap(preview));
                }, "shot-preview").start();
            }
        }

        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        TextView name = new TextView(this);
        name.setText(shots.isEmpty() ? getString(R.string.og_report_shots_none) : getString(R.string.og_report_shots, shots.size()));
        name.setTextSize(15);
        name.setTextColor(ContextCompat.getColor(this, shots.isEmpty() ? R.color.og_muted : R.color.og_text));
        name.setTypeface(ResourcesCompat.getFont(this, R.font.og_plex_regular));
        text.addView(name);
        if (shots.isEmpty()) {
            TextView details = new TextView(this);
            details.setText(R.string.og_report_shots_why);
            details.setTextSize(13);
            details.setTextColor(ContextCompat.getColor(this, R.color.og_muted));
            details.setTypeface(ResourcesCompat.getFont(this, R.font.og_plex_regular));
            text.addView(details);
        }
        row.addView(text, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        return row;
    }

    /** The game's saves, newest first, to pick one for a report. */
    private void pickSave(List<File> saves, java.util.function.Consumer<File> picked) {
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(list);
        final AlertDialog dialog = new FocusDialog(this)
                .setTitle(R.string.og_report_save_pick)
                .setView(scroll)
                .setNegativeButton(R.string.og_cancel, null)
                .create();
        for (File f : saves) {
            LinearLayout row = saveRow(f);
            row.setOnClickListener(v -> {
                dialog.dismiss();
                picked.accept(f);
            });
            list.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        dialog.show();
    }

    /** A save's screenshot, name, date and size; without a save, the prompt to attach one. */
    private LinearLayout saveRow(File save) {
        final float dp = getResources().getDisplayMetrics().density;
        LinearLayout row = new LinearLayout(this);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(Math.round(56 * dp));
        row.setPadding(Math.round(20 * dp), Math.round(6 * dp), Math.round(12 * dp), Math.round(6 * dp));
        row.setBackgroundResource(R.drawable.og_row);

        final ImageView image = new ImageView(this);
        LinearLayout.LayoutParams size;
        if (save == null) {
            image.setImageResource(R.drawable.og_ic_backup);
            image.setColorFilter(ContextCompat.getColor(this, R.color.og_muted));
            size = new LinearLayout.LayoutParams(Math.round(20 * dp), Math.round(20 * dp));
        } else {
            image.setScaleType(ImageView.ScaleType.CENTER_CROP);
            image.setBackgroundColor(ContextCompat.getColor(this, R.color.og_surface));
            size = new LinearLayout.LayoutParams(Math.round(64 * dp), Math.round(36 * dp));
            final int width = size.width;
            new Thread(() -> {
                Bitmap preview = Reports.savePreview(save, width);
                if (preview != null) handler.post(() -> image.setImageBitmap(preview));
            }, "save-preview").start();
        }
        size.setMarginEnd(Math.round(14 * dp));
        row.addView(image, size);

        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        TextView name = new TextView(this);
        name.setText(save == null ? getString(R.string.og_report_save_none) : Reports.saveTitle(save));
        name.setTextSize(15);
        name.setTextColor(ContextCompat.getColor(this, save == null ? R.color.og_muted : R.color.og_text));
        name.setTypeface(ResourcesCompat.getFont(this, R.font.og_plex_regular));
        text.addView(name);
        TextView details = new TextView(this);
        if (save == null) {
            details.setText(R.string.og_report_save_why);
        } else {
            String when = DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(new Date(save.lastModified()));
            details.setText(getString(R.string.og_report_save, when, String.format(Locale.getDefault(), "%.1f", save.length() / 1e6)));
        }
        details.setTextSize(13);
        details.setTextColor(ContextCompat.getColor(this, R.color.og_muted));
        details.setTypeface(ResourcesCompat.getFont(this, R.font.og_plex_regular));
        text.addView(details);
        row.addView(text, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        return row;
    }

    private void sendReport(final Library.Game game, final String problem, final String note, final boolean suggestion, final File save,
                            final List<Uri> shots) {
        // Uploads can take a while; without a sign that it went out, players send the same report again
        Toast.makeText(this, R.string.og_report_sending, Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            try {
                Reports.send(this, game, problem, note, suggestion, save, shots);
                handler.post(() -> {
                    if (isFinishing() || isDestroyed()) Toast.makeText(getApplicationContext(), R.string.og_report_sent, Toast.LENGTH_LONG).show();
                    else message(getString(R.string.og_report_sent));
                });
            } catch (Reports.SaveNotSent e) {
                handler.post(() -> message(getString(R.string.og_report_save_failed, e.getMessage())));
            } catch (Reports.ShotsNotSent e) {
                handler.post(() -> message(getString(R.string.og_report_shots_failed, e.getMessage())));
            } catch (IOException | RuntimeException e) {
                handler.post(() -> message(getString(R.string.og_report_failed, e.getMessage())));
            }
        }, "problem-report").start();
    }

    /** On a phone known not to run the games, warns once per reason; true while the warning shows. */
    private boolean warnUnsupported(final Runnable then) {
        final String blocked = Updates.blocked(this);
        if (blocked != null) {
            new FocusDialog(this)
                    .setTitle(R.string.og_blocked_title)
                    .setMessage(blocked.isEmpty() ? getString(R.string.og_blocked_body) : blocked)
                    .setPositiveButton(android.R.string.ok, null)
                    .show();
            return true;
        }
        final String reason = Updates.unsupported(this);
        if (reason == null || reason.equals(prefs.getString("unsupported_ok", null))) return false;
        new FocusDialog(this)
                .setTitle(R.string.og_unsupported_title)
                .setMessage(reason)
                .setPositiveButton(R.string.og_try_anyway, (d, which) -> {
                    prefs.edit().putString("unsupported_ok", reason).apply();
                    then.run();
                })
                .setNegativeButton(R.string.og_cancel, null)
                .show();
        return true;
    }

    private boolean noticeShowing;

    /** The first notice from the developer this player has not seen yet, once. */
    private void showNotice() {
        if (noticeShowing || isFinishing()) return;
        org.json.JSONArray list = Updates.notices(this);
        Set<String> seen = prefs.getStringSet("notices_seen", java.util.Collections.emptySet());
        for (int i = 0; i < list.length(); ++i) {
            org.json.JSONObject notice = list.optJSONObject(i);
            final String id = notice == null ? "" : notice.optString("id");
            if (id.isEmpty() || seen.contains(id)) continue;
            String text = Updates.localized(notice.opt("text"));
            if (text.isEmpty()) continue;
            noticeShowing = true;
            new FocusDialog(this)
                    .setTitle(R.string.og_notice_title)
                    .setMessage(text)
                    .setPositiveButton(android.R.string.ok, null)
                    .setOnDismissListener(d -> {
                        Set<String> now = new java.util.HashSet<>(prefs.getStringSet("notices_seen", java.util.Collections.emptySet()));
                        now.add(id);
                        prefs.edit().putStringSet("notices_seen", now).apply();
                        noticeShowing = false;
                    })
                    .show();
            return;
        }
    }

    /** Archolos has Polish and Russian voice-overs for every language: which one plays, and downloading or removing them. */
    private void showDonate() {
        final String[] links = {"https://ko-fi.com/solessfir", "https://paypal.me/Solessfir"};
        new FocusDialog(this)
                .setTitle(R.string.og_donate)
                .setItems(new String[]{"Ko-fi", "PayPal"}, (d, which) -> startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(links[which]))))
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    /** The language's own name; English for a phone language the launcher has no texts in, as it shows English then. */
    private static String languageName(Locale locale) {
        if (!java.util.Arrays.asList("de", "es", "pl", "ru").contains(locale.getLanguage())) locale = Locale.ENGLISH;
        String name = locale.getDisplayLanguage(locale);
        return name.isEmpty() ? name : name.substring(0, 1).toUpperCase(locale) + name.substring(1);
    }

    private void showLanguage() {
        final String[] codes = {"", "en", "de", "es", "pl", "ru"};
        final String[] rows = {getString(R.string.og_language_auto), "English", "Deutsch", "Español", "Polski", "Русский"};
        int checked = java.util.Arrays.asList(codes).indexOf(prefs.getString("launcher_language", ""));
        new FocusDialog(this)
                .setTitle(R.string.og_language)
                .setSingleChoiceItems(rows, Math.max(0, checked), (d, which) -> {
                    d.dismiss();
                    prefs.edit().putString("launcher_language", codes[which]).apply();
                    applyGameLanguage();
                })
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    /** Night of the Raven, or Steam's Classic mod: Gothic II without the addon, with its own saves and settings. */
    private void showEdition() {
        final File root = Library.root(this);
        if (root == null) return;
        final Library.Game game = game();
        final boolean classic = Library.classic(root, game);
        final String[] rows = {getString(R.string.og_edition_notr), getString(R.string.og_edition_classic)};
        new FocusDialog(this)
                .setTitle(R.string.og_edition)
                .setSingleChoiceItems(rows, classic ? 1 : 0, (d, which) -> {
                    d.dismiss();
                    if ((which == 1) == classic) return;
                    File from = Library.user(root, game);
                    prefs.edit().putBoolean("g2_classic", which == 1).apply();
                    // The first start of the other version keeps the graphics and the controls
                    GameFiles.copyMissing(from, Library.user(root, game), "Gothic.ini", "Gamepad.ini");
                    render();
                })
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    private void showVoices() {
        final Library.Game game = game();
        File root = Library.root(this);
        if (root == null) return;
        final File dir = new File(root, game.folder);
        final Map<String, Boolean> have = GameFiles.voices(dir);
        final String[] languages = voiceChoices().toArray(new String[0]);
        String[] rows = new String[languages.length];
        for (int i = 0; i < languages.length; i++) {
            Boolean on = have.get(GameFiles.voiceCode(languages[i]));
            int state = on == null ? R.string.og_voice_not_downloaded : on ? R.string.og_voice_in_use : R.string.og_voice_downloaded;
            rows[i] = Library.languageName(languages[i]) + " · " + getString(state);
        }
        new FocusDialog(this)
                .setTitle(R.string.og_voices)
                .setItems(rows, (d, which) -> voiceActions(game, dir, languages[which], have.get(GameFiles.voiceCode(languages[which]))))
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    /**
     * The voice-overs of Archolos to choose from: the DLC the account owns and what is on the phone already.
     * Empty when there is nothing to choose, such as a single voice-over that came with the language.
     */
    private List<String> voiceChoices() {
        List<String> ret = new ArrayList<>();
        File root = Library.root(this);
        if (root == null) return ret;
        Map<String, Boolean> have = GameFiles.voices(new File(root, game().folder));
        Set<Integer> owned = store.owned();
        for (String language : new String[] {"polish", "russian"}) {
            boolean dlc = owned != null && owned.contains(SteamSession.voicePack(language));
            if (dlc || have.containsKey(GameFiles.voiceCode(language))) ret.add(language);
        }
        if (ret.size() == 1 && have.size() == 1 && (owned == null || !owned.contains(SteamSession.voicePack(ret.get(0))))) ret.clear();
        return ret;
    }

    private void voiceActions(final Library.Game game, final File dir, final String language, Boolean on) {
        final String code = GameFiles.voiceCode(language);
        AlertDialog.Builder dialog = new FocusDialog(this)
                .setTitle(Library.languageName(language))
                .setNegativeButton(R.string.og_cancel, null);
        if (on == null) {
            // Like a repair: Steam checks the game and adds only the voices, and the game is unavailable until then
            dialog.setMessage(getString(R.string.og_voice_download_body, game.title))
                    .setPositiveButton(R.string.og_download, (d, which) -> {
                        if (!steamAvailable() || store.account() == null) {
                            signIn();
                            return;
                        }
                        prefs.edit().putString("voices_" + game.appId, language).apply();
                        repair(game);
                    });
        } else {
            if (!on) dialog.setPositiveButton(R.string.og_voice_use, (d, which) -> new Thread(() -> {
                try {
                    GameFiles.selectVoice(dir, code);
                    prefs.edit().putString("voices_" + game.appId, language).apply();
                } catch (IOException e) {
                    handler.post(() -> message(e.getMessage()));
                }
            }, "voices").start());
            dialog.setNeutralButton(R.string.og_voice_remove, (d, which) -> new Thread(() -> {
                try {
                    GameFiles.removeVoice(dir, code);
                    // The other voice-over plays instead of none
                    if (on) for (String other : GameFiles.voices(dir).keySet()) {
                        GameFiles.selectVoice(dir, other);
                        break;
                    }
                    if (language.equals(prefs.getString("voices_" + game.appId, ""))) prefs.edit().remove("voices_" + game.appId).apply();
                } catch (IOException e) {
                    handler.post(() -> message(e.getMessage()));
                }
            }, "voices").start());
        }
        dialog.show();
    }

    private void confirmUninstall() {
        final Library.Game game = game();
        new FocusDialog(this)
                .setTitle(getString(R.string.og_uninstall_title, game.title))
                .setMessage(R.string.og_uninstall_body)
                .setPositiveButton(R.string.og_uninstall, (dialog, which) -> new Thread(() -> {
                    File root = Library.root(this);
                    try {
                        if (root != null) GameFiles.delete(new File(root, game.folder));
                    } catch (IOException e) {
                        handler.post(() -> message(e.getMessage()));
                    }
                }, "game-uninstall").start())
                .setNegativeButton(R.string.og_cancel, null)
                .show();
    }

    private void showAccount(View anchor) {
        PopupMenu menu = new PopupMenu(this, anchor);
        menu.getMenu().add(R.string.og_sign_out);
        menu.setOnMenuItemClickListener(item -> {
            store.clear();
            render();
            return true;
        });
        menu.show();
    }

    private void message(String text) {
        new FocusDialog(this).setMessage(text).setPositiveButton(android.R.string.ok, null).show();
    }

    /** Reads which games the account owns, at most every few minutes; the cached answer shows meanwhile. */
    private void refreshLibrary(boolean force) {
        if (!steamAvailable() || store.account() == null || refreshing) return;
        if (!force && store.owned() != null && refreshed != 0 && SystemClock.uptimeMillis() - refreshed < REFRESH_INTERVAL) return;
        refreshing = true;
        final SteamStore steamStore = store;
        final String ended = getString(R.string.og_session_ended);
        new Thread(() -> readLibrary(steamStore, ended), "steam-library").start();
    }

    @TargetApi(26)
    private static void readLibrary(SteamStore store, String ended) {
        SteamStore.Session saved = store.load();
        SteamSession steam = saved == null ? null : new SteamSession();
        boolean done = false;
        try {
            if (steam != null) {
                steam.connect();
                steam.resume(saved);
                steam.readLibrary(store);
            }
            done = true;
        } catch (SteamSession.Failure e) {
            // Offline keeps the cached library; only an ended session signs out
            Log.w("OpenGothic/Steam", "library refresh: " + e.getMessage());
            if (e.signIn) {
                store.clear();
                refreshError = ended;
                done = true;
            }
        } finally {
            if (steam != null) steam.close();
            libraryFailed = !done;
            refreshed = SystemClock.uptimeMillis();
            refreshing = false;
        }
    }
}

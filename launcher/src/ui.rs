use crate::{
    compat::{self, Report},
    game::{self, Renderer, Screen, Settings},
    i18n::{self as tr, Language},
    mods::{self, Plan},
    preferences::{Appearance, Preferences},
    shortcut,
    store::{Installation, State},
};
use anyhow::{Result, anyhow};
use eframe::egui::*;
use std::path::PathBuf;
use std::sync::Arc;
use std::sync::mpsc::{self, Receiver};
use std::time::Duration;

const BG: Color32 = Color32::from_rgb(16, 20, 21);
const PANEL: Color32 = Color32::from_rgb(26, 31, 32);
const LINE: Color32 = Color32::from_rgb(54, 62, 62);
const TEXT: Color32 = Color32::from_rgb(232, 234, 224);
const GOLD: Color32 = Color32::from_rgb(241, 181, 85);

pub fn run(root: Option<PathBuf>, prefs: Preferences, error: Option<String>) -> Result<()> {
    let icon = image::load_from_memory(shortcut::ICON)?.to_rgba8();
    let options = eframe::NativeOptions {
        viewport: ViewportBuilder::default()
            .with_app_id(shortcut::APP_ID)
            .with_inner_size([1024., 718.])
            .with_min_inner_size([860., 560.])
            .with_icon(IconData {
                width: icon.width(),
                height: icon.height(),
                rgba: icon.into_raw(),
            }),
        ..Default::default()
    };
    eframe::run_native(
        "Monolith VK",
        options,
        Box::new(move |cc| {
            let ctx = &cc.egui_ctx;
            theme(ctx, prefs);
            let image = image::load_from_memory(include_bytes!("../../src/launcher/res_bg.png"))?
                .to_rgba8();
            let pixels = ColorImage::from_rgba_unmultiplied(
                [image.width() as usize, image.height() as usize],
                &image,
            );
            let mut app = Launcher {
                banner: ctx.load_texture("forest", pixels, TextureOptions::LINEAR),
                game: None,
                view: View::default(),
                job: None,
                closing: false,
                status: "",
                error,
                prefs,
            };
            if let Some(path) = root {
                app.open(path);
            }
            Ok(Box::new(app))
        }),
    )
    .map_err(|error| anyhow!("{error}"))
}

fn apply_preferences(ctx: &Context, prefs: Preferences) {
    prefs.language.activate();
    ctx.set_theme(prefs.theme.preference());
    ctx.request_repaint();
}

fn theme(ctx: &Context, prefs: Preferences) {
    apply_preferences(ctx, prefs);
    ctx.all_styles_mut(|s| {
        s.spacing.item_spacing = vec2(10., 9.);
        s.spacing.button_padding = vec2(12., 6.);
        s.spacing.interact_size.y = 31.;
        s.text_styles
            .insert(TextStyle::Body, FontId::proportional(16.));
        s.text_styles
            .insert(TextStyle::Button, FontId::proportional(16.));
        s.text_styles
            .insert(TextStyle::Heading, FontId::proportional(22.));
        let v = &mut s.visuals;
        let rgb = Color32::from_rgb;
        let (field, hover, pressed, accent, line, text) = if v.dark_mode {
            v.panel_fill = BG;
            v.window_fill = PANEL;
            v.weak_text_color = Some(rgb(158, 170, 168));
            v.error_fg_color = rgb(255, 139, 116);
            v.selection.bg_fill = rgb(93, 73, 40);
            (
                rgb(37, 44, 45),
                rgb(53, 62, 61),
                rgb(71, 66, 52),
                GOLD,
                LINE,
                TEXT,
            )
        } else {
            v.panel_fill = rgb(232, 235, 230);
            v.window_fill = rgb(252, 252, 248);
            v.weak_text_color = Some(rgb(83, 97, 95));
            v.error_fg_color = rgb(165, 43, 20);
            v.selection.bg_fill = rgb(255, 222, 167);
            (
                rgb(237, 241, 236),
                rgb(230, 235, 227),
                rgb(252, 227, 187),
                rgb(140, 72, 5),
                rgb(185, 196, 190),
                rgb(30, 40, 39),
            )
        };
        v.extreme_bg_color = v.panel_fill;
        v.override_text_color = Some(text);
        v.selection.stroke = Stroke::new(1.5_f32, accent);
        v.widgets.noninteractive.bg_stroke = Stroke::new(1_f32, line);
        for (w, fill, border) in [
            (&mut v.widgets.inactive, field, line),
            (&mut v.widgets.hovered, hover, accent),
            (&mut v.widgets.active, pressed, accent),
            (&mut v.widgets.open, field, accent),
        ] {
            w.bg_fill = fill;
            w.weak_bg_fill = fill;
            w.bg_stroke = Stroke::new(1_f32, border);
            w.fg_stroke = Stroke::new(1.5_f32, text);
            w.corner_radius = CornerRadius::same(4);
            w.expansion = 0.;
        }
    });
}

#[derive(Default, PartialEq, Copy, Clone)]
enum Page {
    #[default]
    Game,
    Mods,
    Conflicts,
}

enum Dialog {
    Duplicate(String),
    DeleteProfile,
    Remove(String),
    Vulkan,
}

#[derive(Default, PartialEq, Copy, Clone)]
enum Filter {
    #[default]
    All,
    Mods,
    Base,
    Vulkan,
}

#[derive(Default)]
enum Action {
    #[default]
    None,
    Choose,
    Shortcut,
    Import(PathBuf),
    Refresh,
    Play,
    Remove(String),
    Duplicate(String),
}

enum Outcome {
    Imported(String),
    Launched,
}

struct Launcher {
    banner: TextureHandle,
    prefs: Preferences,
    game: Option<Installation>,
    view: View,
    job: Option<Receiver<Result<Outcome>>>,
    closing: bool,
    status: &'static str,
    error: Option<String>,
}

#[derive(Default)]
struct View {
    page: Page,
    dialog: Option<Dialog>,
    action: Action,
    plan: Arc<Plan>,
    report: Report,
    checking: Option<Receiver<Result<Report>>>,
    filter: Filter,
    query: String,
    problem: Option<String>,
    message: String,
}

impl Launcher {
    fn open(&mut self, root: PathBuf) {
        match Installation::open(&root) {
            Ok(game) => {
                self.view = View::default();
                self.view.rebuild(&game);
                self.game = Some(game);
            }
            Err(error) => self.error = Some(format!("{}\n{error:#}", root.display())),
        }
    }

    fn perform(&mut self, ctx: &Context, action: Action) -> Result<()> {
        if matches!(action, Action::Choose) {
            if let Some(root) = rfd::FileDialog::new()
                .set_title(tr::pick_anomaly())
                .pick_folder()
                && self.game.as_ref().is_none_or(|g| g.root != root)
            {
                self.open(root);
            }
            return Ok(());
        }
        let Some(game) = &mut self.game else {
            return Ok(());
        };
        match action {
            Action::Import(_) | Action::Play => {
                game.save()?;
                let (send, recv) = mpsc::channel();
                self.status = if matches!(action, Action::Play) {
                    tr::preparing()
                } else {
                    tr::importing()
                };
                self.job = Some(recv);
                let root = game.root.clone();
                let profile = game.state.current().clone();
                let language = self.prefs.language;
                let ctx = ctx.clone();
                std::thread::spawn(move || {
                    language.activate();
                    let result = if let Action::Import(path) = action {
                        mods::import(&root, &path).map(Outcome::Imported)
                    } else {
                        game::play(&root, &profile).map(|_| Outcome::Launched)
                    };
                    let _ = send.send(result);
                    ctx.request_repaint();
                });
            }
            Action::Shortcut => {
                shortcut::create(&game.root)?;
                self.view.message = tr::shortcut_done().into();
            }
            Action::Duplicate(name) => game.state.duplicate(&name)?,
            Action::Refresh => {
                game.refresh()?;
                self.view.rebuild(game);
                self.view.message = tr::refreshed().into();
            }
            Action::Remove(name) => game.remove(&name)?,
            _ => {}
        }
        Ok(())
    }

    fn poll(&mut self, ctx: &Context) -> Result<()> {
        let Some(receiver) = &self.job else {
            return Ok(());
        };
        ctx.request_repaint_after(Duration::from_millis(50));
        match receiver.try_recv() {
            Ok(Ok(Outcome::Launched)) => {
                self.job = None;
                self.closing = true;
                ctx.send_viewport_cmd(ViewportCommand::Close);
                ctx.request_repaint();
            }
            Ok(Ok(Outcome::Imported(name))) => {
                self.job = None;
                let game = self.game.as_mut().unwrap();
                game.refresh()?;
                self.view.page = Page::Mods;
                self.view.query.clear();
                self.view.message = tr::added(name);
                self.view.rebuild(game);
                game.save()?;
            }
            Ok(Err(error)) => {
                self.job = None;
                return Err(error);
            }
            Err(mpsc::TryRecvError::Disconnected) => {
                self.job = None;
                anyhow::bail!(tr::interrupted());
            }
            Err(mpsc::TryRecvError::Empty) => {}
        }
        Ok(())
    }

    fn draw(&mut self, ctx: &Context) -> Result<()> {
        self.poll(ctx)?;
        self.view.poll_report(ctx);
        let busy = self.job.is_some() || self.closing;
        if self.job.is_some() && !self.closing && ctx.input(|i| i.viewport().close_requested()) {
            ctx.send_viewport_cmd(ViewportCommand::CancelClose);
        }
        let old_prefs = self.prefs;
        let old = self.game.as_ref().map(|g| g.state.clone());
        let view = &mut self.view;
        TopBottomPanel::top("banner")
            .frame(Frame::NONE)
            .show(ctx, |ui| banner(ui, &self.banner));
        if let Some(game) = &mut self.game {
            if !busy && view.dialog.is_none() && self.error.is_none() {
                let dropped = ctx.input(|i| i.raw.dropped_files.clone());
                if dropped.len() > 1 {
                    self.error = Some(tr::one_mod().into());
                } else if let Some(path) = dropped.into_iter().next().and_then(|f| f.path) {
                    view.action = Action::Import(path);
                }
            }
            TopBottomPanel::top("navigation")
                .frame(bar(ctx))
                .show(ctx, |ui| {
                    if busy {
                        ui.disable();
                    }
                    view.navigation(ui, &mut game.state);
                });
            TopBottomPanel::bottom("footer")
                .frame(bar(ctx))
                .show(ctx, |ui| {
                    if busy {
                        ui.disable();
                    }
                    view.footer(ui, game);
                });
            CentralPanel::default()
                .frame(
                    Frame::NONE
                        .fill(ctx.style().visuals.panel_fill)
                        .inner_margin(Margin::symmetric(24, 13)),
                )
                .show(ctx, |ui| {
                    if busy {
                        ui.disable();
                    }
                    match view.page {
                        Page::Game => {
                            ScrollArea::vertical()
                                .id_salt("settings")
                                .auto_shrink([false, false])
                                .show(ui, |ui| {
                                    settings(
                                        ui,
                                        &mut game.state.current_mut().settings,
                                        &game.renderers,
                                    );
                                    if preferences_row(ui, &mut self.prefs, true) {
                                        view.action = Action::Shortcut;
                                    }
                                });
                        }
                        Page::Mods => view.mods(ui, game),
                        Page::Conflicts => {
                            view.conflicts(ui, game.state.current().settings.renderer)
                        }
                    }
                });
            view.dialog(ctx, &mut game.state);
        } else {
            TopBottomPanel::bottom("preferences")
                .frame(Frame::NONE.inner_margin(20))
                .show(ctx, |ui| {
                    preferences_row(ui, &mut self.prefs, false);
                });
            CentralPanel::default().show(ctx, |ui| {
                ui.add_space(ui.available_height() * 0.30);
                ui.vertical_centered(|ui| {
                    ui.heading(tr::locate());
                    ui.label(muted(tr::folder_tip()));
                    ui.add_space(12.);
                    if ui.add(primary(tr::choose_game(), 220.)).clicked() {
                        view.action = Action::Choose;
                    }
                });
            });
        }
        if self.prefs != old_prefs {
            apply_preferences(ctx, self.prefs);
            if let Some(game) = &self.game {
                view.message.clear();
                view.rebuild(game);
            }
            self.prefs.save()?;
        }
        let action = std::mem::take(&mut view.action);
        let refreshed = matches!(action, Action::Refresh);
        if matches!(action, Action::None)
            && let Some(game) = &self.game
            && old.as_ref() != Some(&game.state)
        {
            self.view.message.clear();
        }
        self.perform(ctx, action)?;
        if refreshed {
            ctx.request_repaint();
        }
        if let (Some(old), Some(game)) = (old, &self.game)
            && old != game.state
        {
            if old.current().mods != game.state.current().mods
                || old.current().settings.renderer != game.state.current().settings.renderer
            {
                self.view.rebuild(game);
                ctx.request_repaint();
            }
            game.save()?;
        }
        Ok(())
    }
}

impl eframe::App for Launcher {
    fn update(&mut self, ctx: &Context, _: &mut eframe::Frame) {
        if let Err(e) = self.draw(ctx) {
            self.error = Some(format!("{e:#}"));
        }
        if self.job.is_some() {
            Modal::new("working".into())
                .frame(card(ctx))
                .show(ctx, |ui| {
                    ui.horizontal(|ui| {
                        ui.spinner();
                        ui.heading(self.status);
                    });
                    ui.label(muted(tr::keep_open()));
                    if ui.button(tr::minimize()).clicked() {
                        ctx.send_viewport_cmd(ViewportCommand::Minimized(true));
                    }
                });
        }
        if let Some(error) = &self.error {
            let response = Modal::new("error".into()).frame(card(ctx)).show(ctx, |ui| {
                ui.set_width(440.);
                ui.heading(RichText::new(tr::error()).color(ui.visuals().error_fg_color));
                ui.label(error);
                ui.button(tr::close()).clicked()
            });
            if response.inner || response.should_close() {
                self.error = None;
            }
        }
    }
}

fn bar(ctx: &Context) -> Frame {
    Frame::NONE
        .fill(ctx.style().visuals.window_fill)
        .inner_margin(Margin::symmetric(24, 12))
}

fn card(ctx: &Context) -> Frame {
    Frame::NONE
        .fill(ctx.style().visuals.window_fill)
        .stroke(ctx.style().visuals.widgets.noninteractive.bg_stroke)
        .inner_margin(20)
        .corner_radius(6)
}

fn muted(text: impl Into<String>) -> RichText {
    RichText::new(text).size(14.).weak()
}

fn primary(text: &str, width: f32) -> Button<'_> {
    Button::new(RichText::new(text).size(18.).strong().color(BG))
        .min_size(vec2(width, 48.))
        .fill(GOLD)
        .stroke(Stroke::NONE)
}

fn banner(ui: &mut Ui, image: &TextureHandle) {
    let (r, _) = ui.allocate_exact_size(vec2(ui.available_width(), 128.), Sense::hover());
    let p = ui.painter();
    p.rect_filled(r, 0., BG);
    let art = Rect::from_min_max(pos2(r.right() - 593., r.top()), r.max);
    p.image(
        image.id(),
        art,
        Rect::from_min_max(pos2(0.02, 0.04), pos2(0.98, 0.444)),
        Color32::WHITE,
    );
    let mut mesh = Mesh::default();
    for (x, color) in [(art.left(), BG), (art.left() + 355., Color32::TRANSPARENT)] {
        mesh.colored_vertex(pos2(x, r.top()), color);
        mesh.colored_vertex(pos2(x, r.bottom()), color);
    }
    mesh.add_triangle(0, 1, 2);
    mesh.add_triangle(1, 2, 3);
    p.add(mesh);

    let center = pos2(r.left() + 63., r.center().y);
    for angle in [0., std::f32::consts::TAU / 3., -std::f32::consts::TAU / 3.] {
        let point = |angle: f32, radius: f32| center + Vec2::angled(angle) * radius;
        let mut points = vec![center];
        points.extend((0..=20).map(|i| point(angle + i as f32 * std::f32::consts::PI / 60., 29.)));
        p.add(Shape::convex_polygon(points, GOLD, Stroke::NONE));
    }
    p.circle_filled(center, 10., BG);
    p.circle_filled(center, 6., GOLD);
    p.circle_stroke(center, 37., Stroke::new(1_f32, GOLD));
    let x = r.left() + 119.;
    p.text(
        pos2(x, r.top() + 50.),
        Align2::LEFT_CENTER,
        "MONOLITH  VK",
        FontId::proportional(35.),
        TEXT,
    );
    let platform = if cfg!(windows) { "WINDOWS" } else { "LINUX" };
    p.text(
        pos2(x + 2., r.top() + 84.),
        Align2::LEFT_CENTER,
        format!("X-RAY   /   {platform}   /   x64"),
        FontId::monospace(14.),
        GOLD,
    );
    p.hline(r.x_range(), r.bottom() - 1., Stroke::new(1_f32, LINE));
}

impl View {
    fn rebuild(&mut self, game: &Installation) {
        self.problem = None;
        self.checking = None;
        self.report = Report::default();
        let current = game.state.current();
        let renderer = current.settings.renderer;
        if renderer != Renderer::Vulkan && self.filter == Filter::Vulkan {
            self.filter = Filter::All;
        }
        self.plan = Arc::new(
            mods::plan(&current.mods, &game.library).unwrap_or_else(|e| {
                self.problem = Some(e.to_string());
                Plan::default()
            }),
        );
        if !self.plan.files.is_empty() {
            let plan = Arc::clone(&self.plan);
            let root = game.root.clone();
            let (send, receive) = mpsc::channel();
            self.checking = Some(receive);
            let language = tr::Language::current();
            std::thread::spawn(move || {
                language.activate();
                // Changing profiles or refreshing drops both the old plan and its receiver.
                let report =
                    compat::analyze(&root, &plan, renderer, || Arc::strong_count(&plan) == 1);
                let _ = send.send(report);
            });
        }
    }

    fn poll_report(&mut self, ctx: &Context) {
        let Some(checking) = &self.checking else {
            return;
        };
        match checking.try_recv() {
            Ok(Ok(report)) => self.report = report,
            Ok(Err(error)) => self.problem = Some(format!("{error:#}")),
            Err(mpsc::TryRecvError::Disconnected) => self.problem = Some(tr::interrupted().into()),
            Err(mpsc::TryRecvError::Empty) => {
                ctx.request_repaint_after(Duration::from_millis(80));
                return;
            }
        }
        self.checking = None;
    }

    fn navigation(&mut self, ui: &mut Ui, state: &mut State) {
        ui.horizontal(|ui| {
            for (page, label) in [
                (Page::Game, tr::settings().into()),
                (Page::Mods, tr::mods(state.current().mods.len())),
                (
                    Page::Conflicts,
                    if self.checking.is_some() {
                        tr::conflicts("…")
                    } else if self.problem.is_some() || !self.report.skipped.is_empty() {
                        tr::conflicts("!")
                    } else {
                        tr::conflicts(self.report.rows.len())
                    },
                ),
            ] {
                let active = self.page == page;
                let text = RichText::new(label)
                    .color(if active {
                        ui.visuals().selection.stroke.color
                    } else {
                        ui.visuals().text_color()
                    })
                    .size(17.);
                let response = ui.add(Button::new(text).frame_when_inactive(false));
                if active {
                    ui.painter().hline(
                        response.rect.x_range(),
                        response.rect.bottom() + 10.,
                        Stroke::new(3_f32, ui.visuals().selection.stroke.color),
                    );
                }
                if response.clicked() {
                    self.page = page;
                    self.filter = Filter::All;
                    self.query.clear();
                    self.message.clear();
                }
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if ui
                    .add_enabled(state.profiles.len() > 1, Button::new("−"))
                    .on_hover_text(tr::delete_profile())
                    .clicked()
                {
                    self.dialog = Some(Dialog::DeleteProfile);
                }
                if ui.button("+").on_hover_text(tr::duplicate()).clicked() {
                    self.dialog = Some(Dialog::Duplicate(String::new()));
                }
                ComboBox::from_id_salt("profile")
                    .selected_text(profile_name(&state.current().name))
                    .width(160.)
                    .truncate()
                    .show_ui(ui, |ui| {
                        for (i, p) in state.profiles.iter().enumerate() {
                            ui.selectable_value(&mut state.active, i, profile_name(&p.name));
                        }
                    });
                ui.label(muted(tr::profile()));
            });
        });
    }

    fn footer(&mut self, ui: &mut Ui, game: &Installation) {
        let current = game.state.current();
        let active = current.mods.iter().filter(|m| m.enabled).count();
        let ready = self.problem.is_none()
            && self.checking.is_none()
            && game.renderers.contains(&current.settings.renderer);
        ui.horizontal(|ui| {
            ui.allocate_ui_with_layout(
                vec2(ui.available_width() - 350., 46.),
                Layout::top_down(Align::Min),
                |ui| {
                    ui.spacing_mut().item_spacing.y = 4.;
                    let (text, color) = if let Some(error) = &self.problem {
                        (error.clone(), ui.visuals().error_fg_color)
                    } else if self.checking.is_some() {
                        (tr::checking().into(), ui.visuals().weak_text_color())
                    } else if !ready {
                        (tr::choose_renderer().into(), ui.visuals().error_fg_color)
                    } else if self.report.vk_count != 0 && self.page != Page::Conflicts {
                        (
                            tr::vk_status(self.report.vk_count),
                            ui.visuals().selection.stroke.color,
                        )
                    } else if !self.report.skipped.is_empty() {
                        (tr::partial().into(), ui.visuals().error_fg_color)
                    } else if !self.message.is_empty() {
                        (
                            self.message.clone(),
                            if ui.visuals().dark_mode {
                                Color32::from_rgb(147, 202, 152)
                            } else {
                                Color32::from_rgb(24, 104, 57)
                            },
                        )
                    } else {
                        (
                            tr::summary(active, current.mods.len(), self.plan.files.len()),
                            ui.visuals().text_color(),
                        )
                    };
                    ui.add(Label::new(RichText::new(&text).color(color)).truncate())
                        .on_hover_text(&text);
                    let path = game.root.display().to_string();
                    ui.add(Label::new(muted(&path)).truncate())
                        .on_hover_text(path);
                },
            );
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if ui.add_enabled(ready, primary(tr::play(), 190.)).clicked() {
                    if self.report.vk_count > 0 {
                        self.dialog = Some(Dialog::Vulkan);
                    } else {
                        self.action = Action::Play;
                    }
                }
                if ui.button(tr::change_folder()).clicked() {
                    self.action = Action::Choose;
                }
            });
        });
    }

    fn dialog(&mut self, ctx: &Context, state: &mut State) {
        let Some(dialog) = &mut self.dialog else {
            return;
        };
        let response = Modal::new("manage".into())
            .frame(card(ctx))
            .show(ctx, |ui| {
                ui.set_width(400.);
                let mut accept = false;
                let title = match dialog {
                    Dialog::Duplicate(name) => {
                        ui.heading(tr::new_profile());
                        ui.label(muted(tr::duplicate_tip()));
                        let edit = ui.add(
                            TextEdit::singleline(name)
                                .hint_text(tr::profile_name())
                                .desired_width(385.)
                                .char_limit(40),
                        );
                        edit.request_focus();
                        accept = ui.input(|i| i.key_pressed(Key::Enter));
                        tr::create()
                    }
                    Dialog::DeleteProfile => {
                        ui.heading(tr::delete_question());
                        ui.label(tr::delete_tip(profile_name(&state.current().name)));
                        tr::delete()
                    }
                    Dialog::Remove(name) => {
                        ui.heading(tr::remove_question());
                        ui.label(tr::remove_tip(name));
                        tr::remove()
                    }
                    Dialog::Vulkan => {
                        ui.heading(tr::vk_question());
                        ui.label(tr::vk_prompt(self.report.vk_count));
                        tr::review()
                    }
                };
                let mut close = false;
                ui.horizontal(|ui| {
                    accept |= ui
                        .button(RichText::new(title).color(ui.visuals().selection.stroke.color))
                        .clicked();
                    if matches!(dialog, Dialog::Vulkan) && ui.button(tr::play_anyway()).clicked() {
                        self.action = Action::Play;
                        close = true;
                    }
                    close |= ui.button(tr::cancel()).clicked();
                });
                if accept {
                    match dialog {
                        Dialog::Duplicate(name) => self.action = Action::Duplicate(name.clone()),
                        Dialog::Remove(name) => self.action = Action::Remove(name.clone()),
                        Dialog::Vulkan => {
                            self.page = Page::Conflicts;
                            self.query.clear();
                            self.filter = Filter::Vulkan;
                        }
                        Dialog::DeleteProfile => {
                            state.profiles.remove(state.active);
                            state.active = state.active.saturating_sub(1);
                        }
                    }
                }
                accept || close
            });
        if response.inner || response.should_close() {
            self.dialog = None;
        }
    }

    fn mods(&mut self, ui: &mut Ui, game: &mut Installation) {
        ui.horizontal(|ui| {
            if ui
                .button(RichText::new(tr::zip()).color(ui.visuals().selection.stroke.color))
                .clicked()
                && let Some(path) = rfd::FileDialog::new()
                    .add_filter("ZIP", &["zip"])
                    .pick_file()
            {
                self.action = Action::Import(path);
            }
            if ui.button(tr::folder()).clicked()
                && let Some(path) = rfd::FileDialog::new()
                    .set_title(tr::mod_folder())
                    .pick_folder()
            {
                self.action = Action::Import(path);
            }
            if ui.button(tr::refresh()).clicked() {
                self.action = Action::Refresh;
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                ui.add(
                    TextEdit::singleline(&mut self.query)
                        .desired_width(190.)
                        .hint_text(tr::find_mod()),
                );
            });
        });
        let items = &mut game.state.current_mut().mods;
        if items.is_empty() {
            empty(ui, tr::no_mods(), tr::drop_mod());
            return;
        }
        let query = self.query.to_lowercase();
        ui.label(muted(tr::priority()));
        let mut reorder = None;
        let count = items.len();
        let visible: Vec<_> = (0..count)
            .filter(|&i| query.is_empty() || items[i].name.to_lowercase().contains(&query))
            .collect();
        if visible.is_empty() {
            ui.label(muted(tr::no_results()));
        }
        ScrollArea::vertical().id_salt("mod_list").show_rows(
            ui,
            43.,
            visible.len(),
            |ui, range| {
                for &i in &visible[range] {
                    let item = &mut items[i];
                    let files = game.library.get(&item.name);
                    let name = &item.name;
                    ui.push_id(i, |ui| {
                        Frame::NONE
                            .fill(ui.visuals().window_fill)
                            .inner_margin(Margin::symmetric(12, 6))
                            .corner_radius(4)
                            .show(ui, |ui| {
                                ui.horizontal(|ui| {
                                    ui.label(muted(format!("{:02}", i + 1)).monospace());
                                    switch(ui, &mut item.enabled);
                                    let text = RichText::new(name).color(if files.is_none() {
                                        ui.visuals().error_fg_color
                                    } else if item.enabled {
                                        ui.visuals().text_color()
                                    } else {
                                        ui.visuals().weak_text_color()
                                    });
                                    let width = ui.available_width() - 280.;
                                    ui.allocate_ui_with_layout(
                                        vec2(width, 31.),
                                        Layout::left_to_right(Align::Center),
                                        |ui| {
                                            ui.add(Label::new(text).truncate()).on_hover_text(name);
                                        },
                                    );
                                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                        if ui.button("×").on_hover_text(tr::remove_mod()).clicked()
                                        {
                                            self.dialog = Some(Dialog::Remove(name.clone()));
                                        }
                                        if ui
                                            .add_enabled(i + 1 < count, Button::new("↓"))
                                            .on_hover_text(tr::increase())
                                            .clicked()
                                        {
                                            reorder = Some((i, i + 1));
                                        }
                                        if ui
                                            .add_enabled(i > 0, Button::new("↑"))
                                            .on_hover_text(tr::decrease())
                                            .clicked()
                                        {
                                            reorder = Some((i, i - 1));
                                        }
                                        ui.label(muted(files.map_or_else(
                                            || tr::missing().to_owned(),
                                            |f| tr::files(f.len()),
                                        )));
                                    });
                                });
                            });
                    });
                }
            },
        );
        if let Some((a, b)) = reorder {
            items.swap(a, b);
        }
    }

    fn conflicts(&mut self, ui: &mut Ui, renderer: Renderer) {
        if self.checking.is_some() {
            ui.vertical_centered(|ui| {
                ui.add_space(64.);
                ui.spinner();
                ui.label(tr::checking());
            });
            return;
        }
        let report = &self.report;
        ui.horizontal(|ui| {
            let mut tab = |filter, title, count| {
                ui.selectable_value(&mut self.filter, filter, format!("{title}  {count}"));
            };
            tab(Filter::All, tr::all_files(), report.rows.len());
            tab(Filter::Mods, tr::between_mods(), self.plan.conflicts.len());
            tab(Filter::Base, tr::base(), report.base_count);
            if renderer == Renderer::Vulkan {
                tab(Filter::Vulkan, "Vulkan R5", report.vk_count);
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if ui.button(tr::refresh()).clicked() {
                    self.action = Action::Refresh;
                }
            });
        });
        if let Some(problem) = &self.problem {
            empty(ui, tr::check_error(), problem);
            return;
        }
        if !report.skipped.is_empty() {
            ui.colored_label(
                ui.visuals().error_fg_color,
                tr::skipped(report.skipped.len()),
            )
            .on_hover_text(report.skipped.join("\n"));
        }
        if report.rows.is_empty() {
            if report.skipped.is_empty() {
                empty(ui, tr::no_conflicts(), tr::no_conflicts_tip());
            } else {
                empty(ui, tr::partial(), tr::no_matches());
            }
            return;
        }
        ui.horizontal(|ui| {
            let tip = if self.filter == Filter::Vulkan {
                tr::vk_tip()
            } else {
                tr::override_tip()
            };
            ui.add_sized(
                [ui.available_width() - 255., 30.],
                Label::new(muted(tip)).truncate(),
            )
            .on_hover_text(tip);
            ui.add(
                TextEdit::singleline(&mut self.query)
                    .hint_text(tr::find_conflict())
                    .desired_width(230.),
            );
        });
        let query = self.query.to_lowercase().replace('\\', "/");
        let matches: Vec<_> = report
            .rows
            .iter()
            .filter(|row| {
                let chain = self.plan.conflicts.get(&row.path);
                let visible = match self.filter {
                    Filter::All => true,
                    Filter::Mods => chain.is_some(),
                    Filter::Base => row.base.is_some(),
                    Filter::Vulkan => row.vk.is_some(),
                };
                visible
                    && (query.is_empty()
                        || row.path.to_lowercase().contains(&query)
                        || row
                            .base
                            .as_ref()
                            .is_some_and(|s| s.to_lowercase().contains(&query))
                        || self.plan.files[&row.path]
                            .name
                            .to_lowercase()
                            .contains(&query)
                        || chain.is_some_and(|names| {
                            names
                                .iter()
                                .any(|name| name.to_lowercase().contains(&query))
                        }))
            })
            .collect();
        if matches.is_empty() {
            ui.label(muted(tr::no_matches()));
        }
        ScrollArea::vertical()
            .id_salt(("conflict_list", self.filter as u8, &query))
            .show_rows(ui, 92., matches.len(), |ui, range| {
                for row in &matches[range] {
                    let path = &row.path;
                    let winner = &self.plan.files[path].name;
                    let mut sources = Vec::new();
                    if let Some(base) = &row.base {
                        sources.push(format!("{} ({base})", tr::base()));
                    }
                    if let Some(names) = self.plan.conflicts.get(path) {
                        sources.extend_from_slice(&names[..names.len() - 1]);
                    }
                    let previous = sources.join("   >   ");
                    let accent = ui.visuals().selection.stroke.color;
                    let color = match row.vk {
                        Some(issue) if issue.invalid_texture() => ui.visuals().error_fg_color,
                        Some(_) => accent,
                        None => ui.visuals().weak_text_color(),
                    };
                    Frame::NONE
                        .fill(ui.visuals().window_fill)
                        .inner_margin(Margin::symmetric(12, 9))
                        .corner_radius(4)
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.set_height(74.);
                            ui.spacing_mut().item_spacing.y = 6.;
                            ui.spacing_mut().interact_size.y = 19.;
                            ui.horizontal(|ui| {
                                let width = ui.available_width();
                                ui.allocate_ui_with_layout(
                                    vec2(width * 0.65, 20.),
                                    Layout::left_to_right(Align::Center),
                                    |ui| {
                                        ui.add(
                                            Label::new(RichText::new(path).monospace().size(15.))
                                                .truncate(),
                                        )
                                        .on_hover_text(path);
                                    },
                                );
                                ui.allocate_ui_with_layout(
                                    vec2(ui.available_width(), 20.),
                                    Layout::right_to_left(Align::Center),
                                    |ui| {
                                        ui.add(
                                            Label::new(
                                                RichText::new(winner).color(accent).strong(),
                                            )
                                            .truncate(),
                                        )
                                        .on_hover_text(winner);
                                    },
                                );
                            });
                            if !previous.is_empty() {
                                ui.add(Label::new(muted(&previous)).truncate())
                                    .on_hover_text(previous);
                            }
                            if let Some(vk) = row.vk {
                                let reason = format!("Vulkan R5   ·   {}", vk.detail());
                                ui.add(Label::new(RichText::new(&reason).color(color)).truncate())
                                    .on_hover_text(reason);
                            }
                        });
                }
            });
    }
}

fn profile_name(name: &str) -> &str {
    // Older versions stored the built-in profile name in Ukrainian.
    if name == "Основний" {
        tr::default_profile()
    } else {
        name
    }
}

fn preferences_row(ui: &mut Ui, prefs: &mut Preferences, has_game: bool) -> bool {
    let mut shortcut = false;
    ui.spacing_mut().item_spacing.x = 14.;
    card(ui.ctx())
        .inner_margin(Margin::symmetric(20, 10))
        .show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.label(tr::language());
                select(
                    ui,
                    "language",
                    &mut prefs.language,
                    &[Language::Uk, Language::En],
                    Language::label,
                );
                ui.add_space(12.);
                ui.label(tr::theme());
                select(
                    ui,
                    "appearance",
                    &mut prefs.theme,
                    &[Appearance::Dark, Appearance::Light, Appearance::System],
                    Appearance::label,
                );
                if has_game {
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        shortcut = ui
                            .button(tr::shortcut())
                            .on_hover_text(tr::shortcut_tip())
                            .clicked();
                    });
                }
            });
        });
    shortcut
}

fn empty(ui: &mut Ui, title: &str, body: &str) {
    ui.add_space(88.);
    ui.vertical_centered(|ui| {
        ui.heading(title);
        ui.label(muted(body));
    });
}

fn switch(ui: &mut Ui, value: &mut bool) -> Response {
    let (r, mut response) = ui.allocate_exact_size(vec2(42., 22.), Sense::click());
    if response.clicked() {
        *value = !*value;
        response.mark_changed();
    }
    let knob = ui.ctx().animate_bool(response.id, *value);
    let rect = r.expand(if response.hovered() { 1. } else { 0. });
    ui.painter().rect_filled(
        rect,
        12.,
        if *value {
            ui.visuals().selection.stroke.color
        } else {
            ui.visuals().widgets.noninteractive.bg_stroke.color
        },
    );
    ui.painter().circle_filled(
        pos2(r.left() + 11. + knob * 20., r.center().y),
        8.,
        if *value {
            ui.visuals().window_fill
        } else {
            ui.visuals().weak_text_color()
        },
    );
    response.on_hover_cursor(CursorIcon::PointingHand)
}

fn row(ui: &mut Ui, name: &str, contents: impl FnOnce(&mut Ui)) {
    ui.allocate_ui_with_layout(
        vec2(ui.available_width(), 43.),
        Layout::left_to_right(Align::Center),
        |ui| {
            ui.label(name);
            ui.with_layout(Layout::right_to_left(Align::Center), contents);
        },
    );
}

fn select<T: Copy + PartialEq>(
    ui: &mut Ui,
    id: &str,
    target: &mut T,
    choices: &[T],
    label: impl Fn(T) -> &'static str,
) {
    ComboBox::from_id_salt(id)
        .width(182.)
        .selected_text(label(*target))
        .show_ui(ui, |ui| {
            for &value in choices {
                ui.selectable_value(target, value, label(value));
            }
        });
}

fn settings(ui: &mut Ui, s: &mut Settings, renderers: &[Renderer]) {
    ui.spacing_mut().item_spacing.x = 18.;
    ui.columns(2, |cols| {
        for (index, ui) in cols.iter_mut().enumerate() {
            card(ui.ctx()).show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.set_min_height(318.);
                ui.spacing_mut().item_spacing = vec2(8., 12.);
                ui.heading(
                    RichText::new(if index == 0 {
                        tr::display()
                    } else {
                        tr::launch_options()
                    })
                    .color(ui.visuals().text_color()),
                );
                ui.separator();
                if index == 0 {
                    row(ui, tr::renderer(), |ui| {
                        select(ui, "renderer", &mut s.renderer, renderers, Renderer::label)
                    });
                    row(ui, tr::screen_mode(), |ui| {
                        select(
                            ui,
                            "screen",
                            &mut s.screen,
                            &[Screen::Borderless, Screen::Fullscreen, Screen::Windowed],
                            Screen::label,
                        )
                    });
                    row(ui, tr::resolution(), |ui| {
                        ComboBox::from_id_salt("resolution")
                            .width(182.)
                            .selected_text(format!("{} × {}", s.width, s.height))
                            .show_ui(ui, |ui| {
                                for (w, h) in [
                                    (1280, 720),
                                    (1366, 768),
                                    (1600, 900),
                                    (1920, 1080),
                                    (1920, 1200),
                                    (2560, 1440),
                                    (2560, 1600),
                                    (3440, 1440),
                                    (3840, 2160),
                                    (5120, 1440),
                                ] {
                                    if ui
                                        .selectable_label(
                                            (s.width, s.height) == (w, h),
                                            format!("{w} × {h}"),
                                        )
                                        .clicked()
                                    {
                                        (s.width, s.height) = (w, h);
                                    }
                                }
                                ui.separator();
                                ui.horizontal(|ui| {
                                    ui.add(DragValue::new(&mut s.width).range(640..=16384));
                                    ui.label("×");
                                    ui.add(DragValue::new(&mut s.height).range(480..=16384));
                                });
                            });
                    });
                    row(ui, tr::fps(), |ui| {
                        ui.add(DragValue::new(&mut s.fps).range(0..=500));
                        ui.label(muted(tr::unlimited()));
                    });
                    row(ui, tr::vsync(), |ui| {
                        switch(ui, &mut s.vsync);
                    });
                } else {
                    ui.add_enabled_ui(s.renderer == Renderer::Vulkan, |ui| {
                        row(ui, tr::render_thread(), |ui| {
                            switch(ui, &mut s.render_thread);
                        });
                        row(ui, tr::hud(), |ui| {
                            select(ui, "hud", &mut s.hud, &[0, 1, 2], |v| match v {
                                1 => tr::compact(),
                                2 => tr::extended(),
                                _ => tr::disabled(),
                            })
                        });
                    });
                    row(ui, tr::prefetch(), |ui| {
                        switch(ui, &mut s.prefetch);
                    });
                    row(ui, tr::debug(), |ui| {
                        switch(ui, &mut s.debug);
                    });
                    ui.add_space(2.);
                    ui.label(muted(tr::autosave()));
                }
            });
        }
    });
}

#[test]
fn organizer_clicks_persist_and_show_winner() -> Result<()> {
    let dir = crate::tests::fixture();
    for name in ["North", "South"] {
        let path = dir.path().join("monolith/mods").join(name).join("gamedata");
        std::fs::create_dir_all(&path)?;
        std::fs::write(path.join("same.ltx"), name)?;
    }
    let ctx = Context::default();
    theme(&ctx, Preferences::default());
    let mut launcher = Launcher {
        banner: ctx.load_texture(
            "test",
            ColorImage::filled([1, 1], BG),
            TextureOptions::LINEAR,
        ),
        game: None,
        view: View::default(),
        job: None,
        closing: false,
        status: "",
        error: None,
        prefs: Preferences::default(),
    };
    launcher.open(dir.path().to_owned());
    let mut frame = |events| {
        let input = RawInput {
            system_theme: Some(Theme::Light),
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, vec2(1024., 718.))),
            events,
            ..Default::default()
        };
        let _ = ctx.run(input, |ctx| launcher.draw(ctx).unwrap());
    };
    frame(vec![]);
    let mut click = |x, y| {
        let pos = pos2(x, y);
        frame(vec![EventInput::PointerMoved(pos)]);
        for pressed in [true, false] {
            frame(vec![EventInput::PointerButton {
                pos,
                button: PointerButton::Primary,
                pressed,
                modifiers: Modifiers::NONE,
            }]);
        }
        frame(vec![]);
    };
    use eframe::egui::Event as EventInput;
    // Open Mods, enable both rows, then open Conflicts.
    click(213., 156.);
    click(90., 293.);
    click(90., 345.);
    click(350., 156.);
    assert!(ctx.style().visuals.dark_mode);
    assert!(launcher.view.page == Page::Conflicts);
    assert_eq!(launcher.view.plan.conflicts["same.ltx"], ["North", "South"]);
    drop(launcher);
    let game = Installation::open(dir.path())?;
    assert!(game.state.current().mods.iter().all(|m| m.enabled));
    Ok(())
}

#[test]
fn language_and_appearance_switch_live() {
    use eframe::egui::Event as Input;
    let ctx = Context::default();
    let mut prefs = Preferences::default();
    theme(&ctx, prefs);
    let mut frame = |events: Vec<Input>, system_theme: Theme| {
        let input = RawInput {
            screen_rect: Some(Rect::from_min_size(Pos2::ZERO, vec2(1024., 400.))),
            system_theme: Some(system_theme),
            events,
            ..Default::default()
        };
        let old = prefs;
        let output = ctx.run(input, |ctx| {
            CentralPanel::default().show(ctx, |ui| {
                preferences_row(ui, &mut prefs, true);
            });
        });
        if prefs != old {
            apply_preferences(&ctx, prefs);
        }
        output
            .shapes
            .into_iter()
            .filter_map(|s| match s.shape {
                Shape::Text(t) => Some((t.galley.text().to_owned(), t.pos + t.galley.size() / 2.)),
                _ => None,
            })
            .collect::<std::collections::HashMap<_, _>>()
    };
    let mut texts = frame(vec![], Theme::Light);
    for label in ["Українська", "English", "Dark", "Light", "Light", "System"] {
        let pos = *texts
            .get(label)
            .unwrap_or_else(|| panic!("Missing {label} in {texts:?}"));
        frame(vec![Input::PointerMoved(pos)], Theme::Light);
        for pressed in [true, false] {
            frame(
                vec![Input::PointerButton {
                    pos,
                    button: PointerButton::Primary,
                    pressed,
                    modifiers: Modifiers::NONE,
                }],
                Theme::Light,
            );
        }
        frame(vec![], Theme::Light);
        texts = frame(vec![], Theme::Light);
        if label == "English" {
            assert!(texts.contains_key("Create shortcut"));
            assert!(ctx.style().visuals.dark_mode);
            assert_eq!(
                tr::missing_mod("A"),
                "Mod “A” is missing. Disable or restore it."
            );
        }
        if label == "Light" {
            assert!(!ctx.style().visuals.dark_mode);
        }
    }
    assert!(texts.contains_key("System"));
    frame(vec![], Theme::Dark);
    assert!(ctx.style().visuals.dark_mode);
    Language::Uk.activate();
}

#[test]
fn profile_and_renderer_changes_discard_stale_reports() -> Result<()> {
    let dir = crate::tests::fixture();
    let data = dir.path().join("monolith/mods/Legacy/gamedata/shaders/r3");
    std::fs::create_dir_all(&data)?;
    std::fs::write(data.join("effect.ps"), "DirectX")?;
    let mut game = Installation::open(dir.path())?;
    let mut view = View::default();
    let ctx = Context::default();
    let wait = |view: &mut View| {
        let deadline = std::time::Instant::now() + Duration::from_secs(5);
        while view.checking.is_some() {
            assert!(std::time::Instant::now() < deadline);
            view.poll_report(&ctx);
            std::thread::sleep(Duration::from_millis(1));
        }
        assert!(view.problem.is_none(), "{:?}", view.problem);
    };
    game.state.current_mut().mods[0].enabled = true;
    view.rebuild(&game);
    game.state.duplicate("DX")?;
    game.state.current_mut().settings.renderer = Renderer::Dx11;
    view.rebuild(&game);
    wait(&mut view);
    assert!(view.report.rows.is_empty());
    game.state.active = 0;
    view.rebuild(&game);
    wait(&mut view);
    assert_eq!(view.report.vk_count, 1);
    view.filter = Filter::Vulkan;
    game.state.active = 1;
    view.rebuild(&game);
    wait(&mut view);
    assert!(view.filter == Filter::All);
    assert!(view.report.rows.is_empty());
    Ok(())
}

#[test]
fn launcher_closes_after_game_launch_and_stays_open_on_error() -> Result<()> {
    let dir = crate::tests::fixture();
    let ctx = Context::default();
    theme(&ctx, Preferences::default());
    let mut launcher = Launcher {
        banner: ctx.load_texture(
            "test",
            ColorImage::filled([1, 1], BG),
            TextureOptions::LINEAR,
        ),
        game: None,
        view: View::default(),
        job: None,
        closing: false,
        status: "",
        error: None,
        prefs: Preferences::default(),
    };
    launcher.open(dir.path().to_owned());

    // Launch failure clears job, keeps launcher open, and does not request close.
    let (send, recv) = mpsc::channel();
    send.send(Err(anyhow!("spawn failed")))?;
    launcher.job = Some(recv);
    let mut err = None;
    let out = ctx.run(RawInput::default(), |ctx| {
        err = launcher.draw(ctx).err();
    });
    assert!(err.is_some());
    assert!(launcher.job.is_none());
    assert!(!launcher.closing);
    fn root_cmds(out: &FullOutput) -> &[ViewportCommand] {
        &out.viewport_output[&ViewportId::ROOT].commands
    }
    assert!(!root_cmds(&out).contains(&ViewportCommand::Close));

    // Launch success clears job, sets closing, and emits ViewportCommand::Close.
    let (send, recv) = mpsc::channel();
    send.send(Ok(Outcome::Launched))?;
    launcher.job = Some(recv);
    let out = ctx.run(RawInput::default(), |ctx| {
        launcher.draw(ctx).unwrap();
    });
    assert!(launcher.job.is_none());
    assert!(launcher.closing);
    assert!(root_cmds(&out).contains(&ViewportCommand::Close));

    // Subsequent close request must not be canceled while closing.
    let mut input = RawInput::default();
    input
        .viewports
        .entry(ViewportId::ROOT)
        .or_default()
        .events
        .push(ViewportEvent::Close);
    let out = ctx.run(input, |ctx| {
        launcher.draw(ctx).unwrap();
    });
    assert!(!root_cmds(&out).contains(&ViewportCommand::CancelClose));
    Ok(())
}

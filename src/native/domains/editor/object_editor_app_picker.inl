// Included inside namespace hud, after the shared ObjectEditor controller.
namespace {
std::string objectEditorAppPickerEntryPrefix(std::uint64_t ticket) { return std::to_string(ticket)+":"; }

std::optional<std::size_t> objectEditorAppPickerIndex(std::string_view id,std::string_view prefix) {
    if (!id.starts_with(prefix)) return {};
    id.remove_prefix(prefix.size());
    if (id.empty() || id.size()>std::numeric_limits<std::size_t>::digits10+1 ||
        (id.size()>1 && id.front()=='0')) return {};
    const auto* end=id.data()+id.size();
    std::size_t index{};
    const auto [ptr,error]=std::from_chars(id.data(),end,index);
    return error==std::errc{} && ptr==end?std::optional(index):std::nullopt;
}
}

const nlohmann::json* Probe::objectEditorAppPickerRow(const nlohmann::json& command) const {
    if (command.value("field",std::string{})!="click.target" || objectEditorPending_ ||
        !objectEditorVisible() || objectEditorWindow_->closePending() || !objectEditorInputCurrent(command) ||
        objectEditorDisplayIds()!=objectEditorIds_) return nullptr;
    const auto& editor=objectEditorLastModel_.at("objectEditor");
    if (!command.contains("selectionIds") || command.at("selectionIds")!=editor.at("selectionIds")) return nullptr;
    const auto target=command.value("target",std::string{});
    const auto& rows=editor.at("rows");
    const auto row=std::ranges::find_if(rows,[&](const auto& entry) {
        return objectEditorRowMatches(entry,"click.target",target) &&
            entry.value("kind",std::string{})=="launchTarget" && !entry.value("disabled",false) &&
            !entry.value("portableLaunchOnly",false) && entry.contains("targets") && !entry.at("targets").empty();
    });
    return row==rows.end()?nullptr:&*row;
}

bool Probe::objectEditorAppPickerCurrent(const nlohmann::json& command) const {
    const auto& view=objectEditorAppPicker_;
    if (!view || command.value("pickerId",std::string{})!=view->id ||
        command.value("clientId",std::string{})!=view->context.at("clientId").get_ref<const std::string&>() ||
        command.value("target",std::string{})!=view->context.value("target",std::string{})) return false;
    const auto* row=objectEditorAppPickerRow(command);
    return row && row->at("targets")==view->targets;
}

void Probe::clearObjectEditorAppPicker() noexcept {
    if (!objectEditorAppPicker_) return;
    objectEditorAppPicker_.reset();
    if (objectEditorAppPickerWorker_) objectEditorAppPickerWorker_->cancelView();
}

void Probe::resetObjectEditorAppPickerCatalog() noexcept {
    objectEditorAppPicker_.reset();
    if (objectEditorAppPickerWorker_) objectEditorAppPickerWorker_->resetCatalog();
}

bool Probe::objectEditorAppPickerCommand(const nlohmann::json& command,std::string_view action) {
    using nlohmann::json;
    const bool open=action=="objectEditor.appPickerOpen";
    const bool icons=action=="objectEditor.appPickerIcons";
    if (!open && !icons && action!="objectEditor.appPickerClose") return false;
    const auto id=command.find("pickerId");
    if (id==command.end() || !id->is_string() || id->get_ref<const std::string&>().size()>128 ||
        !validRequestIdentity(id->get_ref<const std::string&>())) return true;
    const auto& pickerId=id->get_ref<const std::string&>();
    const auto catalogUnavailable=[&] {
        if (objectEditorWindow_) objectEditorWindow_->postEvent({
            {"kind","objectEditorAppPickerCatalog"},{"pickerId",pickerId},{"status","unavailable"}});
    };
    try {
        if (open) {
            const auto client=command.value("clientId",std::string{});
            const auto* row=objectEditorAppPickerRow(command);
            if (client.empty() || client.size()>128 || !row) {catalogUnavailable();return true;}
            json context={{"pickerId",pickerId},{"clientId",client},{"field","click.target"}};
            for (const auto* key:{"session","targetVersion","sceneId","targetEpoch","bindingToken","selectionIds","target"})
                if (command.contains(key)) context[key]=command.at(key);
            clearObjectEditorAppPicker();
            objectEditorAppPicker_.emplace(ObjectEditorAppPicker{pickerId,++objectEditorAppPickerTicket_,
                std::move(context),row->at("targets"),{}});
            if (!objectEditorAppPickerWorker_)
                objectEditorAppPickerWorker_=std::make_unique<ApplicationPickerWorker>(controls_,objectEditorAppPickerReady);
            auto& view=*objectEditorAppPicker_;
            view.catalog=objectEditorAppPickerWorker_->open(view.ticket);
            if (view.catalog) publishObjectEditorAppPickerCatalog(view);
        } else if (icons) {
            if (!objectEditorAppPickerCurrent(command)) return true;
            const auto entries=command.find("entryIds");
            if (entries==command.end() || !entries->is_array() || entries->empty() ||
                entries->size()>ApplicationPickerWorker::iconBatchLimit) return true;
            const auto& view=*objectEditorAppPicker_;
            const auto prefix=objectEditorAppPickerEntryPrefix(view.ticket);
            std::vector<std::size_t> indices;
            indices.reserve(entries->size());
            for (const auto& entry:*entries) {
                const auto* entryId=entry.get_ptr<const std::string*>();
                if (!entryId || entryId->size()>64) return true;
                if (const auto index=objectEditorAppPickerIndex(*entryId,prefix))
                    indices.push_back(*index);
            }
            if (indices.size()!=entries->size() || !objectEditorAppPickerWorker_ ||
                !objectEditorAppPickerWorker_->requestIcons(view.ticket,view.catalog,std::move(indices))) {
                auto fallback=json::array();
                for (const auto& entry:*entries) fallback.push_back({{"id",entry},{"source",""}});
                objectEditorWindow_->postEvent({{"kind","objectEditorAppPickerIcons"},{"pickerId",pickerId},
                    {"icons",std::move(fallback)}});
            }
        } else if (objectEditorAppPicker_ && pickerId==objectEditorAppPicker_->id &&
            command.value("clientId",std::string{})==objectEditorAppPicker_->context.at("clientId").get_ref<const std::string&>() &&
            command.value("session",std::string{})==objectEditorAppPicker_->context.at("session").get_ref<const std::string&>()) {
            clearObjectEditorAppPicker();
        }
    } catch (...) {
        if (open) catalogUnavailable();
    }
    return true;
}

LaunchPickerResult Probe::pickObjectEditorApplication(const nlohmann::json& command) {
    constexpr auto canceled=HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (!objectEditorAppPickerCurrent(command) || command.at("targets")!=objectEditorAppPicker_->targets)
        return {canceled,{}};
    const auto entry=command.find("entryId");
    const auto& view=*objectEditorAppPicker_;
    const auto* id=entry==command.end()?nullptr:entry->get_ptr<const std::string*>();
    const auto index=id?objectEditorAppPickerIndex(*id,objectEditorAppPickerEntryPrefix(view.ticket)):std::nullopt;
    if (!view.catalog || !index || *index>=view.catalog->apps.size()) return {E_INVALIDARG,{}};
    const auto& app=view.catalog->apps[*index];
    return {S_OK,LaunchAction{app.name,false,LaunchType::Application,app.shellId}};
}

void Probe::publishObjectEditorAppPickerCatalog(const ObjectEditorAppPicker& view) {
    auto entries=nlohmann::json::array();
    if (view.catalog) {
        const auto prefix=objectEditorAppPickerEntryPrefix(view.ticket);
        const auto& apps=view.catalog->apps;
        entries.get_ref<nlohmann::json::array_t&>().reserve(apps.size());
        for (std::size_t i=0;i<apps.size();++i)
            entries.push_back({{"id",prefix+std::to_string(i)},{"name",libraryUtf8(apps[i].name)}});
    }
    objectEditorWindow_->postEvent({{"kind","objectEditorAppPickerCatalog"},{"pickerId",view.id},
        {"status",view.catalog?"ok":"unavailable"},{"entries",std::move(entries)}});
}

void Probe::receiveObjectEditorAppPicker() {
    using nlohmann::json;
    if (!objectEditorAppPickerWorker_) return;
    auto result=objectEditorAppPickerWorker_->take();
    if (!result || !objectEditorAppPicker_ || result->ticket!=objectEditorAppPicker_->ticket) return;
    try {
        auto& view=*objectEditorAppPicker_;
        if (!objectEditorAppPickerCurrent(view.context)) {clearObjectEditorAppPicker();return;}
        if (result->listing) {
            if (result->catalog && SUCCEEDED(result->catalog->code))
                view.catalog=std::move(result->catalog);
            publishObjectEditorAppPickerCatalog(view);
        } else {
            const auto prefix=objectEditorAppPickerEntryPrefix(view.ticket);
            auto icons=json::array();
            for (auto& icon:result->icons)
                icons.push_back({{"id",prefix+std::to_string(icon.index)},{"source",std::move(icon.source)}});
            objectEditorWindow_->postEvent({{"kind","objectEditorAppPickerIcons"},{"pickerId",view.id},{"icons",std::move(icons)}});
        }
    } catch (...) {clearObjectEditorAppPicker();}
}

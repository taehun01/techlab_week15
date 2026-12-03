// Standalone check with the engine's actual sol2/Lua caller-environment behavior.
#include <sol/sol.hpp>
#include <iostream>
int main() {
    sol::state lua;
    lua.open_libraries(sol::lib::base,sol::lib::math,sol::lib::string,sol::lib::table,sol::lib::coroutine);
    lua.set_function("FindNavPath",[](sol::this_environment caller,sol::this_state state,sol::table goal,int,int) {
        sol::state_view view(state);
        sol::object points=sol::lua_nil;
        if(!caller) return std::make_tuple(std::string("Error"),points);
        sol::environment& env=caller;
        sol::optional<sol::table> owner=env["obj"];
        if(!owner) return std::make_tuple(std::string("Error"),points);
        sol::table path=view.create_table(); path[1]=goal;
        points=path;
        return std::make_tuple(std::string("Success"),points);
    });
    lua.script(R"(
        function FVector(x,y,z) return {x=x,y=y,z=z} end
        Navigation=assert(loadfile('MyProject/Content/Scripts/GarenDemoMinionNavigation.lua'))()
        function Require() return Navigation end
    )");
    sol::environment env(lua,sol::create,lua.globals());
    env["obj"]=lua.script("return {Location=FVector(0,0,-10000),SetCollisionEnabled=function()end}");
    sol::protected_function regression=lua.load("local ok,status=pcall(FindNavPath,FVector(0,0,0),1000,600);assert(ok and status=='Error','direct pcall must reproduce lost owner context')");
    sol::set_environment(env,regression);
    auto reproduced=regression();
    if(!reproduced.valid()){sol::error error=reproduced;std::cerr<<error.what();return 1;}
    sol::protected_function script=lua.load_file("MyProject/Content/Scripts/GarenDemoNavQuery.lua");
    sol::set_environment(env,script);
    sol::protected_function_result loaded=script();
    if(!loaded.valid()) { sol::error error=loaded;std::cerr<<error.what();return 1; }
    sol::protected_function begin=env["BeginPlay"];
    auto result=begin();if(!result.valid()){sol::error error=result;std::cerr<<error.what();return 1;}
    auto checked=lua.safe_script("local s,p=Navigation.Find(FVector(100,200,0),FVector(300,400,0));assert(s=='Success' and #p==1,s)",sol::script_pass_on_error);
    if(!checked.valid()){sol::error error=checked;std::cerr<<error.what();return 1;}
    sol::table owner=env["obj"];sol::table at=owner["Location"];
    if(at.get<double>("z")!=-10000) return 1;
    std::cout<<"PASS actual sol2 caller environment and query actor restoration\n";
}

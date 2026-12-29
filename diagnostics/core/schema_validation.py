"""Small dependency-free validator for the schema keywords used by diag.v1."""
from __future__ import annotations
from datetime import datetime

def validate(instance, schema):
    errors=[]
    root=schema
    def check(value, rule, path):
        if "$ref" in rule:
            target=root
            for part in rule["$ref"].removeprefix("#/").split("/"):
                target=target[part.replace("~1","/").replace("~0","~")]
            check(value,target,path); return
        if "const" in rule and value != rule["const"]: errors.append(f"{path}: expected const {rule['const']!r}")
        if "enum" in rule and value not in rule["enum"]: errors.append(f"{path}: value outside enum")
        expected=rule.get("type")
        types=expected if isinstance(expected,list) else [expected] if expected else []
        def matches(kind):
            return {"object":lambda: isinstance(value,dict),"array":lambda: isinstance(value,list),"string":lambda: isinstance(value,str),"boolean":lambda: isinstance(value,bool),"integer":lambda: isinstance(value,int) and not isinstance(value,bool),"number":lambda: isinstance(value,(int,float)) and not isinstance(value,bool),"null":lambda: value is None}[kind]()
        if types and not any(matches(t) for t in types): errors.append(f"{path}: wrong type, expected {types}"); return
        if isinstance(value,dict):
            for key in rule.get("required",[]):
                if key not in value: errors.append(f"{path}: missing {key}")
            properties=rule.get("properties",{})
            for key,item in value.items():
                if key in properties: check(item,properties[key],f"{path}.{key}")
                elif rule.get("additionalProperties") is False: errors.append(f"{path}: unexpected {key}")
        if isinstance(value,list) and "items" in rule:
            for index,item in enumerate(value): check(item,rule["items"],f"{path}[{index}]")
        if isinstance(value,str):
            if len(value)<rule.get("minLength",0): errors.append(f"{path}: too short")
            if rule.get("format")=="date-time":
                try: datetime.fromisoformat(value.replace("Z","+00:00"))
                except ValueError: errors.append(f"{path}: invalid date-time")
        if isinstance(value,int) and not isinstance(value,bool) and value<rule.get("minimum",float("-inf")): errors.append(f"{path}: below minimum")
    check(instance,schema,"$")
    return errors
